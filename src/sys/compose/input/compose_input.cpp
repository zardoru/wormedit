#include "sys/compose/input/compose_input.h"
#include "sys/app/application_edit_inputs.h"
#include "sys/compose/input/compose_input_internal.h"
#include "sys/compose/input/compose_minimap_navigation.h"
#include "sys/compose/input/compose_navigation.h"
#include "sys/compose/input/compose_navigation_input.h"
#include "sys/compose/actions/compose_note_to_bgm.h"
#include "sys/compose/input/compose_playhead_skip.h"
#include "sys/compose/compose_scroll_geometry.h"
#include "sys/compose/compose_semantic_layer_commands.h"
#include "sys/compose/compose_sound_selection.h"
#include <wormedit/core/chart_clipboard.h>

#include <wormedit/core/dead_span_rules.h>
#include <wormedit/core/snap.h>
#include <wormedit/core/span_manipulation.h>
#include <wormedit/audio/decoder.h>
#include <wormedit/core/audio_offset_editor.h>
#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/bpm_editor.h>
#include <wormedit/core/command.h>
#include <wormedit/core/grid.h>
#include <wormedit/core/kiai_spans.h>
#include <wormedit/core/marker_editor.h>
#include <wormedit/core/measure_editor.h>
#include <wormedit/core/note_label_editor.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/semantic_layer_editor.h>
#include <wormedit/core/sv_recipe.h>
#include <wormedit/core/timing.h>
#include <wormedit/core/timing_lane_controller.h>
#include <wormedit/core/virtual_canvas.h>
#include <wormedit/core/workspace.h>

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <numeric>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace wormedit::sys {
using namespace compose_input_detail;
using namespace compose_navigation_input_detail;

namespace compose_input_detail {

auto validate_bmson_marker_positions(
    const wormedit::chart_indices_t& indices,
    std::span<const wormedit::bmson_sound_marker_insertion_t> markers) -> std::string {
    using namespace wormedit;
    const auto* measure_index = indices.measures ? &*indices.measures : nullptr;
    if (!measure_index) {
        return "BMSON marker target has invalid chart geometry.";
    }
    for (std::size_t index = 0; index < markers.size(); ++index) {
        if (!(*measure_index).row_of( markers[index].position)) {
            return "BMSON marker target is outside exact chart geometry.";
        }
        const auto repeated = std::ranges::any_of(markers.first(index), [&](const auto& prior) {
            return prior.position == markers[index].position;
        });
        if (repeated) {
            return "BMSON razor segment visits the same snapped row twice.";
        }
    }
    return {};
}

auto find_bmson_marker_channel(const wormedit::chart_document_t& chart,
                              wormedit::object_id_t reference)
    -> std::pair<const wormedit::bgm_event_t*, const wormedit::sound_channel_t*> {
    using namespace wormedit;
    const bgm_event_t* semantic{};
    for (const auto& measure : chart.measures) {
        const auto event = std::ranges::find(measure.bgm_events, reference, &bgm_event_t::id);
        if (event != measure.bgm_events.end()) {
            semantic = &*event;
            break;
        }
    }
    if (!semantic || !semantic->sound_channel_event) {
        return {semantic, nullptr};
    }
    const auto channel = std::ranges::find_if(chart.sound_channels, [&](const auto& candidate) {
        return std::ranges::any_of(candidate.events, [&](const auto& event) {
            return event.id == *semantic->sound_channel_event;
        });
    });
    return {semantic, channel == chart.sound_channels.end() ? nullptr : &*channel};
}

auto validate_bmson_marker_channel(
    const wormedit::sound_channel_t& channel,
    std::span<const wormedit::bmson_sound_marker_insertion_t> markers) -> std::string {
    for (const auto& marker : markers) {
        const auto occupied = std::ranges::any_of(channel.events, [&](const auto& event) {
            return event.position == marker.position;
        });
        if (occupied) {
            return "A marker or playable event already occupies this sound-channel pulse.";
        }
    }
    return {};
}

auto validate_bmson_marker_draft(
    const application_command_state_t::bmson_marker_draft_t* draft,
    std::span<const wormedit::bmson_sound_marker_insertion_t> markers) -> std::string {
    if (markers.size() > 256 ||
        (draft && (draft->markers.size() > 256 ||
                   markers.size() > 256 - draft->markers.size()))) {
        return "A BMSON marker batch can contain at most 256 pulses.";
    }
    if (!draft) {
        return {};
    }
    for (const auto& marker : markers) {
        const auto repeated = draft->has_position(marker.position);
        if (repeated) {
            return "That BMSON pulse is already staged.";
        }
    }
    return {};
}

} // namespace compose_input_detail

auto application_command_state_t::bga_draw_stroke_t::propose(
    const wormedit::ui::compose_input_action_t& input,
    const compose_input_detail::compose_input_context_t& context,
    const wormedit::chart_document_t& chart,
    bool erase) -> bga_draw_stroke_outcome_t {
    const auto bgm = input.resource_role == wormedit::resource_role_t::bgm;
    if (!erase && !bgm) {
        const auto& resources = context.environment.document.history.document.resources;
        const auto resource = std::ranges::find(resources, input.resource_id,
            &wormedit::resource_entry_t::id);
        if (resource == resources.end() || std::ranges::find(resource->roles,
            wormedit::resource_role_t::bga) == resource->roles.end()) return {};
    }
    const auto& measures = context.environment.document.history.indices(chart.id)->measures;
    if (!measures) return {.diagnostics = measures.error()};
    return {.value = bga_draw_stroke_proposal_t{
        .stamp = wormedit::chart_stamp_t::from(context.environment.document.history.document, chart.id),
        .payload = {.resource = input.resource_id.value ? std::optional{input.resource_id}
                                                 : std::nullopt,
                    .erase = erase, .geometry = *measures}}};
}

auto application_command_state_t::bga_draw_stroke_t::is_lane_valid(const wormedit::ui::compose_input_action_t& input) -> bool {
    if (input.resource_role == wormedit::resource_role_t::bgm) return input.lane_id.value != 0;
    return input.bga_lane_kind_valid &&
        wormedit::editor_bga_lane_index(input.bga_lane_kind);
}

auto application_command_state_t::bga_draw_stroke_t::revise(
    wormedit::chart_stamp_t captured, const wormedit::ui::compose_input_action_t& input,
    const wormedit::chart_document_t& chart, const wormedit::editor_interaction_state_t& state,
    std::optional<uint64_t> row, bool is_beginning) -> bga_draw_stroke_outcome_t {
    if (!row || !is_lane_valid(input)) return {};
    if (is_beginning) last_row = *row;
    const auto grid = wormedit::edit_snap_grid(chart, state);
    if (!grid.denominator) return {};
    const auto kind = static_cast<uint8_t>(input.bga_lane_kind);
    const auto [first, last] = std::minmax(last_row, *row);
    auto current = first;
    for (;;) {
        if (visited.emplace(current, kind).second) {
            if (targets.size() >= 50'000) return {};
            const auto position = (geometry).position_at( current);
            if (!position) return {};
            targets.push_back({*position, static_cast<wormedit::visual_event_kind_t>(kind)});
        }
        if (current == last) break;
        const auto next = wormedit::adjacent_snap_canvas_row(chart, geometry, current,
            grid, geometry.total_rows, true);
        if (!next || *next > last) return {};
        current = *next;
    }
    last_row = *row;
    return {.value = bga_draw_stroke_proposal_t{
        .stamp = captured, .payload = std::move(*this)}};
}

auto application_command_state_t::bmson_marker_draft_t::has_position(
    wormedit::local_position_t position) const -> bool {
    return std::ranges::find(markers, position,
        &wormedit::bmson_sound_marker_insertion_t::position) != markers.end();
}

auto application_command_state_t::bmson_razor_stroke_t::propose(
    const wormedit::document_history_t& history, wormedit::chart_id_t chart,
    const bmson_marker_draft_proposal_t* markers, wormedit::object_id_t reference,
    wormedit::snap_grid_t snap, wormedit::local_position_t position)
    -> bmson_razor_stroke_outcome_t {
    if (!markers || !markers->stamp.is_current(history.document, chart,
            wormedit::document_identity_policy_t::revision_only) ||
        markers->payload.reference != reference || !markers->payload.has_position(position))
        return {};
    return {.value = bmson_razor_stroke_proposal_t{
        .stamp = wormedit::chart_stamp_t::from(history.document, chart),
        .payload = {.reference = reference, .snap = snap,
                    .last_position = position}}};
}

auto application_command_state_t::bmson_razor_stroke_t::revise(
    wormedit::chart_stamp_t captured, wormedit::local_position_t prepared_position)
    -> bmson_razor_stroke_outcome_t {
    last_position = prepared_position;
    return {.value = bmson_razor_stroke_proposal_t{
        .stamp = captured, .payload = std::move(*this)}};
}

auto application_command_state_t::bmson_marker_draft_t::propose(
    const wormedit::document_history_t& history, const wormedit::editor_interaction_state_t& state,
    wormedit::object_id_t reference,
    std::span<const wormedit::bmson_sound_marker_insertion_t> markers)
    -> bmson_marker_draft_outcome_t {
    std::optional<bmson_marker_draft_proposal_t> previous;
    return revise(history, state, previous, reference, markers);
}

auto application_command_state_t::bmson_marker_draft_t::revise(
    const wormedit::document_history_t& history, const wormedit::editor_interaction_state_t& state,
    std::optional<bmson_marker_draft_proposal_t>& draft, wormedit::object_id_t reference,
    std::span<const wormedit::bmson_sound_marker_insertion_t> markers)
    -> bmson_marker_draft_outcome_t {
    using namespace wormedit;
    if (markers.empty()) {
        return {.diagnostics = diagnostic_t{.severity = diagnostic_severity_t::info,
            .code = diagnostic_code_t::invalid_stage, .message = "BMSON razor remains on the current snapped row."}};
    }
    if (state.selected_objects.size() != 1 ||
        state.selected_objects.front().kind != editor_selection_object_kind_t::bgm_event ||
        state.selected_objects.front().id != reference) {
        return {.diagnostics = diagnostic_t{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::invalid_stage, .message = "Select one BMSON BGM marker to choose its sound channel."}};
    }
    const auto* chart = history.read_chart(state.chart);
    if (chart == nullptr || chart->source_family != format_family_t::bmson) {
        return {.diagnostics = diagnostic_t{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::invalid_stage, .message = "The selected chart is not a BMSON chart."}};
    }
    if (auto validation = validate_bmson_marker_positions(*history.indices(chart->id), markers);
        !validation.empty()) {
        return {.diagnostics = diagnostic_t{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::invalid_stage, .message = std::move(validation)}};
    }
    const auto [semantic, channel] = find_bmson_marker_channel(*chart, reference);
    if (!semantic || !semantic->sound_channel_event) {
        return {.diagnostics = diagnostic_t{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::invalid_stage, .message = "The selected BGM marker has no retained BMSON sound event."}};
    }
    if (!channel) {
        return {.diagnostics = diagnostic_t{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::invalid_stage, .message = "The selected BMSON sound channel is unavailable."}};
    }
    if (auto validation = validate_bmson_marker_channel(*channel, markers);
        !validation.empty()) {
        return {.diagnostics = diagnostic_t{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::invalid_stage, .message = std::move(validation)}};
    }
    if (draft && !draft->stamp.is_current(history.document, state.chart,
                                  document_identity_policy_t::revision_only)) {
        draft.reset();
    }
    if (draft && draft->payload.reference != reference) {
        return {.diagnostics = diagnostic_t{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::invalid_stage, .message = "Commit or cancel the current BMSON marker batch before choosing another channel."}};
    }
    if (auto validation = validate_bmson_marker_draft(draft ? &draft->payload : nullptr, markers);
        !validation.empty()) {
        return {.diagnostics = diagnostic_t{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::invalid_stage, .message = std::move(validation)}};
    }
    auto pending = draft ? std::move(*draft) : bmson_marker_draft_proposal_t{
        .stamp = chart_stamp_t::from(history.document, state.chart),
        .payload = {.reference = reference}};
    pending.payload.markers.insert(pending.payload.markers.end(), markers.begin(), markers.end());
    return {.value = std::move(pending)};
}

auto application_command_state_t::bmson_marker_draft_t::revise(
    wormedit::chart_stamp_t captured, std::vector<wormedit::bmson_sound_marker_insertion_t> prepared)
    -> bmson_marker_draft_outcome_t {
    markers = std::move(prepared);
    return {.value = bmson_marker_draft_proposal_t{
        .stamp = captured, .payload = std::move(*this)}};
}

auto propose_bmson_bgm_markers(const wormedit::document_history_t& history,
                             const wormedit::editor_interaction_state_t& state,
                             application_command_state_t& application_state,
                             wormedit::object_id_t reference,
                             std::span<const wormedit::bmson_sound_marker_insertion_t> markers,
                             wormedit::notification_severity_t* severity) -> std::string {
    if (severity) *severity = wormedit::notification_severity_t::warning;
    auto& draft = application_state.project.compose_gesture.bmson_marker_draft;
    auto revised = application_command_state_t::bmson_marker_draft_t::revise(
        history, state, draft, reference, markers);
    if (!revised.value) {
        if (severity && markers.empty()) *severity = wormedit::notification_severity_t::hint;
        return revised.diagnostics ? std::move(revised.diagnostics->message) : std::string{};
    }
    draft = std::move(revised.value);
    if (severity) *severity = wormedit::notification_severity_t::hint;
    return markers.size() == 1 ? "BMSON marker staged at the exact snapped row."
                               : "BMSON razor segment staged at exact snapped rows.";
}

auto propose_bmson_bgm_marker(const wormedit::document_history_t& history,
                            const wormedit::editor_interaction_state_t& state,
                            application_command_state_t& application_state,
                            wormedit::object_id_t reference, wormedit::local_position_t position,
                            bool restart, wormedit::notification_severity_t* severity) -> std::string {
    const std::array markers{wormedit::bmson_sound_marker_insertion_t{.position = position, .restart = restart}};
    return propose_bmson_bgm_markers(history, state, application_state, reference, markers, severity);
}


auto find_bmson_marker_source(const wormedit::chart_document_t& chart,
                               wormedit::object_id_t bgm_event)
    -> std::optional<bmson_marker_source_t> {
    using namespace wormedit;
    if (chart.source_family != format_family_t::bmson) {
        return std::nullopt;
    }
    for (const auto& measure : chart.measures) {
        const auto semantic = std::ranges::find(measure.bgm_events, bgm_event,
                                                &bgm_event_t::id);
        if (semantic == measure.bgm_events.end() || !semantic->sound_channel_event) {
            continue;
        }
        for (const auto& channel : chart.sound_channels) {
            const auto source = std::ranges::find(channel.events,
                *semantic->sound_channel_event, &sound_channel_event_t::id);
            if (source != channel.events.end() && !source->playable &&
                source->position == semantic->position) {
                return bmson_marker_source_t{
                    .source_lane = semantic->source_lane,
                    .position = semantic->position,
                    .source_event = source->id,
                    .channel = &channel};
            }
        }
    }
    return std::nullopt;
}

auto selected_bmson_waveform_source(compose_scene_cache_t& cache,
                                    const wormedit::chart_document_t& chart, std::uint64_t revision,
                                    wormedit::object_id_t bgm_event)
    -> std::optional<compose_scene_cache_t::channel_waveform_selection_t> {
    if (cache.waveform.channel_waveform_selection && cache.waveform.channel_waveform_selection->chart == chart.id &&
        cache.waveform.channel_waveform_selection->revision == revision &&
        cache.waveform.channel_waveform_selection->bgm_event == bgm_event)
        return cache.waveform.channel_waveform_selection;
    cache.waveform.channel_waveform_selection.reset();
    const auto marker = find_bmson_marker_source(chart, bgm_event);
    if (marker) {
        cache.waveform.channel_waveform_selection = compose_scene_cache_t::channel_waveform_selection_t{
            .chart = chart.id,
            .revision = revision,
            .bgm_event = bgm_event,
            .channel = marker->channel->id,
            .source_lane = marker->source_lane,
            .asset = marker->channel->source_clip.source};
    }
    return cache.waveform.channel_waveform_selection;
}

namespace compose_input_detail {

// A placement that created a note auditions it while the click-audition preference is on.
void audition_created_note(bool enabled, const wormedit::document_history_t& history,
                           const wormedit::editor_interaction_state_t& state,
                           wormedit::editor_interaction_result_t& result) {
    if (!enabled || !result.accepted || !result.document_changed || !result.created_note) return;
    result.audition = wormedit::editor_object_audition_request_t{
        .document_revision = history.document.revision,
        .chart = state.chart,
        .object = {wormedit::editor_selection_object_kind_t::note, *result.created_note}};
}


auto dispatch_compose_keyboard_input(
    const wormedit::ui::compose_input_action_t& input, wormedit::document_history_t& history,
    wormedit::workspace_controller_t& workspace, wormedit::editor_interaction_state_t& state,
    wormedit::editor_navigation_input_controller_t& navigation_input,
    application_command_state_t& application, wormedit::editor_interaction_result_t& result,
    std::string_view& accepted, const wormedit::notification_sink_t* notifications,
    compose_scene_cache_t& scene_cache)
    -> compose_input_family_result_t {
    switch (input.kind) {
    case WORM_UI_COMPOSE_INPUT_ARM_NOTE_KIND:
        result = wormedit::arm_note_kind(history, state,
            input.note_kind);
        accepted = "Note kind armed.";
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP:
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS:
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE:
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_CANCEL:
        return dispatch_compose_navigation_input(input, history, state, navigation_input,
                                                 application, notifications);
    case WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_BACKWARD:
    case WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_FORWARD:
    case WORM_UI_COMPOSE_INPUT_DELETE_SELECTION:
        return dispatch_compose_cursor_input(input, history, state, application, notifications);
    case WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS:
    {
        auto pressed = dispatch_compose_lane_key_press(input, history, state, application, scene_cache, result, accepted);
        audition_created_note(application.preferences.editor_preferences.audition_on_click, history, state, result);
        return pressed;
    }
    case WORM_UI_COMPOSE_INPUT_LANE_KEY_RELEASE:
    {
        auto released = dispatch_compose_lane_key_release(input, history, workspace, state, result,
                                                          accepted);
        audition_created_note(application.preferences.editor_preferences.audition_on_click, history, state, result);
        return released;
    }
    default:
        return {};
    }
}

auto dispatch_compose_navigation_input(
    const wormedit::ui::compose_input_action_t& input, wormedit::document_history_t& history,
    wormedit::editor_interaction_state_t& state,
    wormedit::editor_navigation_input_controller_t& navigation_input,
    application_command_state_t& application,
    const wormedit::notification_sink_t* notifications) -> compose_input_family_result_t {
    using namespace wormedit;
    switch (input.kind) {
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP: {
        const auto navigation = compose_navigation_action(input.navigation_action);
        if (!navigation || navigation_measure_count(*navigation) == 0)
            return compose_input_family_result_t::from(
                "Compose measure navigation step used an unknown action.");
        editor_navigation_action_batch_t batch;
        batch.actions[batch.count++] = *navigation;
        auto dispatched = compose_input_family_result_t::continue_batch(
            dispatch_compose_navigation_actions(batch, history, state, &application,
                                                notifications));
        dispatched.outcome.delivery = notifications ? compose_feedback_delivery_t::none
                                                    : compose_feedback_delivery_t::message;
        return dispatched;
    }
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS: {
        const auto navigation = compose_navigation_action(input.navigation_action);
        if (!navigation) {
            return compose_input_family_result_t::from(
                "Compose navigation input used an unknown action.");
        }
        const auto status = dispatch_compose_navigation_actions(
            navigation_input.press(*navigation, static_cast<std::uint64_t>(SDL_GetTicks())),
            history, state, &application, notifications);
        auto dispatched = compose_input_family_result_t::continue_batch(status);
        dispatched.outcome.delivery = notifications ? compose_feedback_delivery_t::none
                                                    : compose_feedback_delivery_t::message;
        return dispatched;
    }
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE: {
        const auto navigation = compose_navigation_action(input.navigation_action);
        if (!navigation) {
            return compose_input_family_result_t::from(
                "Compose navigation release used an unknown action.");
        }
        navigation_input.release(*navigation);
        return compose_input_family_result_t::continue_batch("Compose navigation key released.");
    }
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_CANCEL:
        navigation_input.cancel();
        return compose_input_family_result_t::continue_batch("Compose navigation canceled.");
    default:
        return {};
    }
}

auto dispatch_compose_cursor_input(const wormedit::ui::compose_input_action_t& input,
                                   wormedit::document_history_t& history,
                                   wormedit::editor_interaction_state_t& state,
                                   application_command_state_t& application,
                                   const wormedit::notification_sink_t* notifications)
    -> compose_input_family_result_t {
    using namespace wormedit;
    if (input.kind != WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_BACKWARD &&
        input.kind != WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_FORWARD) return {};
    editor_navigation_action_batch_t batch;
    batch.actions[batch.count++] = input.kind == WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_FORWARD
        ? editor_navigation_action_t::cursor_forward : editor_navigation_action_t::cursor_backward;
    return compose_input_family_result_t::continue_batch(
        dispatch_compose_navigation_actions(batch, history, state, &application, notifications));
}

auto note_paint_sound(const wormedit::ui::compose_input_action_t& input)
    -> std::optional<wormedit::resource_id_t> {
    if (input.resource_id.value == 0) return std::nullopt;
    return input.resource_id;
}

// A stroke or lane-key release advances once, only after creating notes with its sound.
void advance_sound_after_paint_commit(const wormedit::editor_interaction_result_t& result,
                                      std::optional<wormedit::resource_id_t> sound,
                                      bool notes_created) {
    if (!sound || !result.document_changed || !notes_created) return;
    worm_ui_frontend_resource_placed(sound->value, 0);
}

auto retained_bmson_source_geometry(const wormedit::document_history_t& history,
    const compose_scene_cache_t& cache, const wormedit::chart_document_t& chart,
    wormedit::asset_id_t asset) -> std::optional<wormedit::bmson_source_geometry_t> {
    const auto& index = cache.stems.stem_index;
    if (!cache.is_scene_key_current(history.document, chart, compose_scene_key_policy_t::stem_geometry)) return std::nullopt;
    const auto binding = std::ranges::find(index.key()->bindings, asset,
        &wormedit::audio::decoded_source_binding_t::asset);
    if (binding == index.key()->bindings.end() || !binding->source_sample_rate || !binding->source_frame_count)
        return std::nullopt;
    return wormedit::bmson_source_geometry_t{asset, binding->source_sample_rate, *binding->source_frame_count};
}

auto compose_stem_geometry(const wormedit::document_history_t& history,
    const wormedit::editor_interaction_state_t& state, const compose_scene_cache_t& cache,
    std::optional<wormedit::resource_id_t> sound) -> std::optional<wormedit::bmson_source_geometry_t> {
    using namespace wormedit;
    if (!sound) return std::nullopt;
    const auto* chart = history.read_chart(state.chart);
    const auto resource = std::ranges::find(history.document.resources, *sound, &resource_entry_t::id);
    if (chart == nullptr || resource == history.document.resources.end())
        return std::nullopt;
    return retained_bmson_source_geometry(history, cache, *chart, resource->asset);
}

auto dispatch_compose_lane_key_press(const wormedit::ui::compose_input_action_t& input,
                                     wormedit::document_history_t& history,
                                     wormedit::editor_interaction_state_t& state,
                                     application_command_state_t& application, compose_scene_cache_t& cache,
                                     wormedit::editor_interaction_result_t& result,
                                     std::string_view& accepted) -> compose_input_family_result_t {
    using namespace wormedit;
    if (input.lane_id.value == 0) {
        return compose_input_family_result_t::from("Lane-key input did not identify a chart lane.");
    }
    if (!application.project.compose_gesture.note_paint_mode_active &&
        (!state.selected_notes.empty() || std::ranges::any_of(state.selected_objects, [](const auto& object) {
            return object.kind == editor_selection_object_kind_t::note ||
                   object.kind == editor_selection_object_kind_t::bgm_event;
        }))) {
        result = dispatch_editor_action(
            history, state,
            assign_selected_objects_to_lane_action_t{input.lane_id, input.successive});
        accepted = input.successive ? "Next selected object assigned to lane."
                                    : "Selected objects assigned to lane.";
    } else {
        result = dispatch_editor_action(
            history, state, begin_lane_key_hold_gesture_action_t{input.lane_id,
                                                               note_paint_sound(input),
                application.preferences.editor_preferences.move_collision_policy == move_collision_policy_t::displace_to_bgm,
                compose_stem_geometry(history, state, cache, note_paint_sound(input))});
        advance_sound_after_paint_commit(result, note_paint_sound(input), result.created_note.has_value());
        accepted = result.document_changed ? "Lane-key note updated." : "Lane hold started; move the edit cursor and release the key to finish.";
    }
    return compose_input_family_result_t::continue_with_result();
}

auto lane_key_sound(const wormedit::editor_interaction_state_t& state, std::uint64_t lane)
    -> std::optional<wormedit::resource_id_t> {
    if (state.hold() && (lane == 0 || state.hold()->lane.value == lane))
        return state.hold()->sound;
    const auto found = std::ranges::find(state.additional_keyboard_holds(), wormedit::lane_id_t{lane},
                                        &wormedit::pending_hold_t::lane);
    return found == state.additional_keyboard_holds().end() ? std::nullopt : found->sound;
}

auto dispatch_compose_lane_key_release(const wormedit::ui::compose_input_action_t& input,
                                       wormedit::document_history_t& history,
                                       wormedit::workspace_controller_t&,
                                       wormedit::editor_interaction_state_t& state,
                                       wormedit::editor_interaction_result_t& result,
                                       std::string_view& accepted)
    -> compose_input_family_result_t {
    using namespace wormedit;
    if (((state.hold() != nullptr) &&
                state.hold()->gesture_source == hold_gesture_source_t::keyboard_lane) ||
               !state.additional_keyboard_holds().empty()) {
        const auto sound = lane_key_sound(state, input.lane_id.value);
        result = dispatch_editor_action(
            history, state, release_lane_key_hold_gesture_action_t{input.lane_id});
        advance_sound_after_paint_commit(result, sound, result.created_note.has_value());
        accepted = result.document_changed ? "Lane hold committed." : "Lane hold released.";
    } else {
        result.accepted = true;
        accepted = "Lane key released.";
    }
    return compose_input_family_result_t::continue_with_result();
}


auto begin_bmson_bgm_move(const wormedit::ui::compose_input_action_t& input, bmson_compose_context_t& context)
    -> compose_input_family_result_t {
    using namespace wormedit;
    auto& [environment, action, state, gesture_active] = context;
    auto& history = environment.document.history;
    auto& application_state = environment.commands;
    if (gesture_active)
        return compose_input_family_result_t::from(
            "Finish or cancel the active Compose gesture before moving a BGM event.");
    const auto result = dispatch_editor_action(history, state,
        begin_note_move_gesture_action_t{input.object_id,
            application_state.preferences.editor_preferences.move_collision_policy == move_collision_policy_t::displace_to_bgm});
    return result.accepted
               ? compose_input_family_result_t::continue_batch("Selected-object move started.")
               : compose_input_family_result_t::from(result.diagnostics.empty()
                                                         ? "Selected-object move could not start."
                                                         : result.diagnostics.front().message);
}


auto revise_bmson_draft_marker(const wormedit::ui::compose_input_action_t& input,
                             bmson_compose_context_t& context) -> compose_input_family_result_t {
    using namespace wormedit;
    auto& [environment, action, state, gesture_active] = context;
    auto& history = environment.document.history;
    auto& application_state = environment.commands;
    if (gesture_active)
        return compose_input_family_result_t::from(
            "Finish or cancel the active Compose gesture before editing a staged BMSON region.");
    auto& draft = application_state.project.compose_gesture.bmson_marker_draft;
    if (!draft || input.object_id.value == 0 || input.object_id.value > draft->payload.markers.size())
        return compose_input_family_result_t::from("The staged BMSON region edit expired.");
    if (!draft->stamp.is_current(history.document, state.chart,
                                  document_identity_policy_t::revision_only))
        return compose_input_family_result_t::from(stale_action_message("BMSON region edit"));
    auto proposed = draft->payload.markers;
    const auto index = static_cast<std::size_t>(input.object_id.value - 1);
    if (input.kind == WORM_UI_COMPOSE_INPUT_BMSON_REMOVE_DRAFT) {
        proposed.erase(proposed.begin() + index);
        if (proposed.empty()) {
            draft.reset();
            return compose_input_family_result_t::continue_batch(
                "The last staged BMSON region was removed.");
        }
    } else if (input.kind == WORM_UI_COMPOSE_INPUT_BMSON_TOGGLE_DRAFT_RESTART) {
        proposed[index].restart = !proposed[index].restart;
    } else {
        const auto lane = input.kind == WORM_UI_COMPOSE_INPUT_BMSON_ASSIGN_DRAFT_TO_ACTIVE_LANE
                              ? std::optional<lane_id_t>{state.active_lane}
                              : std::nullopt;
        if (proposed[index].playable_lane == lane)
            return compose_input_family_result_t::continue_batch(
                "Staged BMSON region already has that assignment.", notification_severity_t::info,
                notification_source_t::edit);
        proposed[index].playable_lane = lane;
    }
    auto temporary = wormedit::document_history_t::from(history.document, 1);
    const auto checked = insert_bmson_sound_markers(temporary,
                                                    draft->stamp.chart, draft->payload.reference, proposed);
    if (!checked)
        return compose_input_family_result_t::stop_with_feedback(
            checked.diagnostics.empty() ? "Staged BMSON region edit could not be validated."
                                        : checked.diagnostics.front().message,
            checked.diagnostics.empty()
                ? notification_severity_t::warning
                : to_notification_severity(checked.diagnostics.front().severity),
            notification_source_t::edit);
    auto revised = draft->revise(std::move(proposed));
    draft = std::move(revised.value);
    const auto message = input.kind == WORM_UI_COMPOSE_INPUT_BMSON_REMOVE_DRAFT
                             ? "Staged BMSON region removed."
                         : input.kind == WORM_UI_COMPOSE_INPUT_BMSON_TOGGLE_DRAFT_RESTART
                             ? "Staged BMSON region continuation/restart toggled."
                         : input.kind == WORM_UI_COMPOSE_INPUT_BMSON_ASSIGN_DRAFT_TO_ACTIVE_LANE
                             ? "Staged BMSON region assigned to the active key lane."
                             : "Staged BMSON region assigned to BGM.";
    return compose_input_family_result_t::continue_batch(message);
}

auto toggle_bmson_restart(const wormedit::ui::compose_input_action_t& input, bmson_compose_context_t& context)
    -> compose_input_family_result_t {
    using namespace wormedit;
    auto& [environment, action, state, gesture_active] = context;
    auto& history = environment.document.history;
    if (gesture_active)
        return compose_input_family_result_t::from(
            "Finish or cancel the active Compose gesture before editing a BMSON reset.");
    const auto* chart = history.read_chart(state.chart);
    if (chart == nullptr)
        return compose_input_family_result_t::from(
            "The selected BMSON chart is no longer available.");
    std::optional<object_id_t> source_event;
    for (const auto& measure : chart->measures) {
        const auto event =
            std::ranges::find(measure.bgm_events, input.object_id, &bgm_event_t::id);
        if (event != measure.bgm_events.end()) {
            source_event = event->sound_channel_event;
            break;
        }
    }
    if (!source_event)
        return compose_input_family_result_t::from(
            "This BGM tile has no BMSON sound-channel slice to reset.");
    const auto applied = toggle_bmson_sound_channel_restart(
        history, state.chart, *source_event);
    if (!applied.diagnostics.empty())
        return compose_input_family_result_t::stop_with_feedback(
            applied.diagnostics.front().message,
            to_notification_severity(applied.diagnostics.front().severity),
            notification_source_t::edit);
    if (!applied.applied)
        return compose_input_family_result_t::stop_with_feedback(
            "BMSON restart state did not change.", notification_severity_t::info,
            notification_source_t::edit);
    auto outcome = compose_action_outcome_t::from("BMSON slice restart toggled.",
                                                  notification_severity_t::success,
                                                  notification_source_t::edit, true);
    outcome.rebind_failure = "BMSON restart changed, but workspace rebinding failed.";
    outcome.rebind_feedback_policy = compose_rebind_feedback_policy_t::document_only;
    outcome.is_rebind_severity_diagnostic = false;
    return compose_input_family_result_t::from(std::move(outcome));
}

auto retained_bmson_source_geometry(const bmson_compose_context_t& context,
    const wormedit::chart_document_t& chart, wormedit::asset_id_t asset)
    -> std::optional<wormedit::bmson_source_geometry_t> {
    return retained_bmson_source_geometry(
        context.environment.document.history, context.environment.controls.cache, chart, asset);
}

auto bmson_stem_drop_matches(const wormedit::song_document_t& document,
    const wormedit::chart_document_t& chart, std::uint64_t resource, wormedit::object_id_t channel) -> bool {
    const auto bindings = wormedit::bmson_channel_resource_bindings(document, chart.id);
    const auto found = std::ranges::find(bindings, wormedit::resource_id_t{resource},
        &wormedit::bmson_channel_resource_binding_t::resource);
    return found != bindings.end() && !found->ambiguous && found->channel == channel;
}

auto apply_bmson_draw_point(const wormedit::ui::compose_input_action_t& input,
    bmson_compose_context_t& context, const wormedit::chart_document_t& chart,
    wormedit::local_position_t position) -> wormedit::document_command_result_t {
    using namespace wormedit;
    if (input.kind == WORM_UI_COMPOSE_INPUT_BMSON_PACKED_DRAW)
        return insert_bmson_packed_one_shot(context.environment.document.history, chart.id,
                                            object_id_t{input.lane_id.value},
                                            input.resource_id, position);
    const auto lane = std::ranges::find(chart.bgm_source_lanes,
        object_id_t{input.lane_id.value}, &bgm_source_lane_t::id);
    if (lane == chart.bgm_source_lanes.end() || !lane->stem_channel)
        return {.revision = context.environment.document.history.document.revision,
                .diagnostics = {{.severity = diagnostic_severity_t::error,
                                 .code = diagnostic_code_t::invalid_id,
                                 .message = "The stem lane is no longer available."}}};
    const auto channel = std::ranges::find(chart.sound_channels, *lane->stem_channel,
        &sound_channel_t::id);
    if (channel == chart.sound_channels.end())
        return {.revision = context.environment.document.history.document.revision,
                .diagnostics = {{.severity = diagnostic_severity_t::error,
                                 .code = diagnostic_code_t::invalid_id,
                                 .message = "The stem channel is no longer available."}}};
    if (input.resource_role == wormedit::resource_role_t::bgm &&
        !bmson_stem_drop_matches(context.environment.document.history.document, chart, input.resource_id.value,
                                 channel->id))
        return {.revision = context.environment.document.history.document.revision,
                .diagnostics = {{.severity = diagnostic_severity_t::error,
                                 .code = diagnostic_code_t::dangling_resource,
                                 .message = "Drop this stem source onto its own lane."}}};
    return wormedit::insert_bmson_stem_point(
        context.environment.document.history, chart.id, channel->id, position,
        input.kind == WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART,
        retained_bmson_source_geometry(context, chart, channel->source_clip.source));
}


void update_compose_viewport_pointer_input(const wormedit::ui::frame_input_t& frame,
                                           wormedit::viewport_input_controller_t& viewport_input,
                                           compose_scene_cache_t& scene_cache,
                                           double bgm_pane_width, double bgm_pane_left_pixels,
                                           double viewport_width_pixels) {
    using namespace wormedit;
    if (frame.compose_input_ownership != 0) {
        viewport_input.modal_opened();
        scene_cache.frame.viewport_autoscroll_active = false;
    } else if (!frame.shortcuts.window_focused) {
        viewport_input.focus_lost();
        scene_cache.frame.viewport_autoscroll_active = false;
    } else {
        if (frame.compose_viewport_middle_click) {
            const auto middle_click_pane =
                bgm_pane_width > 0.0 &&
                        std::isfinite(frame.compose_viewport_middle_click_x_pixels) &&
                        frame.compose_viewport_middle_click_x_pixels >=
                            bgm_pane_left_pixels &&
                        frame.compose_viewport_middle_click_x_pixels <=
                            viewport_width_pixels
                    ? viewport_pane_t::bgm
                    : viewport_pane_t::chart;
            viewport_input.middle_click(middle_click_pane,
                                        frame.compose_viewport_middle_click_x_pixels,
                                        frame.compose_viewport_middle_click_y_pixels);
            scene_cache.frame.viewport_autoscroll_active = viewport_input.is_autoscroll_active();
            if (scene_cache.frame.viewport_autoscroll_active) {
                scene_cache.frame.viewport_autoscroll_anchor_x_pixels =
                    frame.compose_viewport_middle_click_x_pixels;
                scene_cache.frame.viewport_autoscroll_anchor_y_pixels =
                    frame.compose_viewport_middle_click_y_pixels;
            }
        }
        if (frame.compose_viewport_pointer_valid) {
            viewport_input.update_autoscroll_pointer(frame.compose_viewport_pointer_x_pixels,
                                                     frame.compose_viewport_pointer_y_pixels);
            scene_cache.frame.viewport_autoscroll_pointer_x_pixels =
                frame.compose_viewport_pointer_x_pixels;
            scene_cache.frame.viewport_autoscroll_pointer_y_pixels =
                frame.compose_viewport_pointer_y_pixels;
        }
    }
    if (frame.compose_inputs.size() != 0 && !frame.compose_viewport_middle_click) {
        if (viewport_input.is_normal_edit_press()) {
            scene_cache.frame.viewport_autoscroll_active = false;
        }
    }
}

void update_compose_pointer_hover(const wormedit::ui::frame_input_t& frame, bool gesture_active,
                                  const wormedit::chart_document_t* chart,
                                  const wormedit::editor_interaction_view_model_t* interaction_view,
                                  std::uint64_t revision, double field_left_pixels,
                                  double field_width_pixels, compose_scene_cache_t& scene_cache,
                                  const wormedit::editor_preferences_t& preferences) {
    using namespace wormedit;
    scene_cache.frame.paint_pointer = frame.compose_has_pointer_hover && !gesture_active
        ? std::optional{std::pair{frame.compose_pointer_hover_x_pixels,
                                  frame.compose_pointer_hover_y_pixels}} : std::nullopt;
    if (!frame.compose_has_pointer_hover || gesture_active || !chart || !interaction_view) {
        scene_cache.frame.hover.reset();
    } else {
        if (const auto* index = scene_cache.hit_test_index_for(*chart, revision)) {
            scene_cache.frame.hover = hover_editor_object(
                *chart, *index, *interaction_view,
                {.x_pixels = frame.compose_pointer_hover_x_pixels,
                 .y_pixels = compose_source_y(frame.compose_pointer_hover_y_pixels,
                                              interaction_view->viewport_height_pixels,
                                              compose_field_downscroll(*chart, preferences)),
                 .field_left_pixels = field_left_pixels,
                 .field_width_pixels = field_width_pixels,
                 .hit_radius_pixels = 8.0,
                 .note_head_height_pixels = scene_cache.frame.preview_scene_request.note_head_height_pixels,
                 .split_stage_gutter_pixels = scene_cache.frame.preview_scene_request.split_stage_gutter_pixels,
                 .scope = {.notes = true, .bgm = false, .timing = false, .bga = false}});
        }
    }
}


void arm_compose_note_layers(wormedit::editor_interaction_state_t& state,
                             const application_command_state_t& app,
                             const wormedit::chart_document_t& chart) {
    if (app.project.semantic_layer.semantic_layer_target_none) {
        state.armed_note_layers.emplace();
        return;
    }
    if (!app.project.semantic_layer.semantic_layer_target) {
        state.armed_note_layers.reset();
        return;
    }
    const auto layer = std::ranges::find(chart.semantic_layers, *app.project.semantic_layer.semantic_layer_target,
                                        &wormedit::semantic_layer_t::id);
    if (layer != chart.semantic_layers.end() && !layer->locked)
        state.armed_note_layers.emplace(1, layer->id);
    else
        state.armed_note_layers.reset();
}

auto apply_resource_paint_input(const wormedit::ui::compose_input_action_t& input,
    compose_gesture_context_t& context, wormedit::object_id_t note) -> compose_input_family_result_t {
    using namespace wormedit;
    if (input.kind == WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_BEGIN) {
        const auto& source = context.environment.commands.project.compose_gesture;
        const auto resource = source.draw_source_kind == 1 && source.draw_source_id
            ? std::optional{resource_id_t{source.draw_source_id}} : std::nullopt;
        const auto* chart = context.environment.document.history.read_chart(context.state.chart);
        const auto hitsample = chart && context.state.has_hitsound_palette(chart->source_family)
            ? std::optional{context.state.armed_hitsample.value_or(osu_hitsample_t{})} : std::nullopt;
        if (!resource && !hitsample) return compose_input_family_result_t::from("Arm a Sample resource or choose osu! hitsounds before painting.");
        context.result = dispatch_editor_action(context.environment.document.history, context.state,
            begin_resource_paint_gesture_action_t{.resource = resource, .hitsample = hitsample, .note = note});
        context.accepted = "Keysound paint stroke started.";
    } else {
        const bool release = input.kind == WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_RELEASE;
        context.result = dispatch_editor_action(context.environment.document.history, context.state,
            update_resource_paint_gesture_action_t{.note = note,
                .operation = release ? proposal_operation_t::apply : proposal_operation_t::revise});
        context.accepted = release ? "Keysound paint stroke released." : "Keysound paint preview updated.";
    }
    return compose_input_family_result_t::continue_with_result();
}

auto semantic_layer_paint_armed(const application_command_state_t& app) -> bool {
    return app.project.compose_gesture.semantic_layer_paint_mode_active &&
           app.project.semantic_layer.semantic_layer_target.has_value() && !app.project.semantic_layer.semantic_layer_target_none;
}

auto semantic_layer_paint_target_editable(const application_command_state_t& app,
                                          const wormedit::semantic_layer_t* layer) -> bool {
    return !app.project.semantic_layer.semantic_layer_target_none && layer && layer->visible && !layer->locked;
}


auto apply_semantic_layer_paint_target(const wormedit::ui::compose_input_action_t& input,
    compose_gesture_context_t& context, const semantic_layer_paint_target_t& target,
    const wormedit::semantic_layer_t* layer,
    wormedit::semantic_layer_paint_mode_t mode) -> compose_input_family_result_t {
    using namespace wormedit;
    auto& [environment, state, result, accepted] = context;
    auto& history = environment.document.history;
    auto& application_state = environment.commands;
    const auto target_id = target.note.value_or(target.bgm_event.value_or(object_id_t{}));
    if (input.kind == WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_BEGIN) {
        result = begin_compose_layer_paint(history, state,
            application_state.project.semantic_layer.semantic_layer_target_none,
            layer ? layer->id : layer_id_t{}, target_id, true, target.bgm_event,
            mode);
        accepted = target.bgm_event ? "BGM semantic-layer paint stroke started."
                                    : "Semantic-layer paint stroke started.";
    } else if (input.kind == WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_UPDATE) {
        result = dispatch_editor_action(history, state,
            update_semantic_layer_paint_gesture_action_t{
                .note = target.note.value_or(object_id_t{}), .pointer_captured = true,
                .bgm_event = target.bgm_event});
        accepted = "Semantic-layer paint preview updated.";
    } else {
        result = finish_compose_layer_paint(history, state, target_id, target.bgm_event);
        accepted = result.document_changed ? "Semantic-layer paint stroke committed."
                                           : "Semantic-layer paint stroke released.";
    }
    return compose_input_family_result_t::continue_with_result();
}

auto handle_empty_semantic_layer_paint_target(const wormedit::ui::compose_input_action_t& input,
    compose_gesture_context_t& context) -> compose_input_family_result_t {
    using namespace wormedit;
    auto& history = context.environment.document.history;
    auto& state = context.state;
    auto& result = context.result;
    auto& accepted = context.accepted;
    if (input.kind == WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_BEGIN)
        return compose_input_family_result_t::from(
            "Begin semantic-layer painting over a note or BGM event.");
    if (input.kind == WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_UPDATE) {
        result.accepted = true;
        accepted = "Semantic-layer paint moved between chart objects.";
    } else {
        result = finish_compose_layer_paint(history, state, {});
        accepted = result.document_changed ? "Semantic-layer paint stroke committed."
                                           : "Semantic-layer paint stroke released.";
    }
    return compose_input_family_result_t::continue_with_result();
}

auto handle_inactive_semantic_layer_paint(compose_gesture_context_t& context)
    -> compose_input_family_result_t {
    using namespace wormedit;
    auto& history = context.environment.document.history;
    auto& state = context.state;
    auto& result = context.result;
    auto& accepted = context.accepted;
    if (state.gesture<wormedit::pending_semantic_layer_paint_gesture_t>()) {
        result = dispatch_editor_action(history, state, cancel_editor_gesture_action_t{});
        accepted = "Semantic-layer paint stroke canceled because paint mode is inactive.";
    } else {
        result.accepted = true;
        accepted = "Semantic-layer paint input ignored because paint mode is inactive.";
    }
    return compose_input_family_result_t::continue_with_result();
}

#if defined(WORMEDIT_HAS_AUDIO_DECODER)

#endif

// Latest BPM change or timing anchor strictly before the beat row; that row is where the fit
// anchors.

auto focus_compose_note_label(const wormedit::ui::compose_input_action_t& input,
                              compose_input_context_t& context,
                              wormedit::editor_interaction_result_t& result,
                              std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    const auto* chart = context.chart();
    const auto view = compose_view_for_state(context.environment.document.history, context.state);
    if (!chart || !view)
        return "The selected chart field is no longer available.";
    const auto* index = context.environment.controls.cache.hit_test_index_for(
        *chart, context.environment.document.history.document.revision);
    if (!index)
        return "The chart field hover index is unavailable.";
    const auto hover = hover_editor_object(
        *chart, *index,
        *view,
        {.x_pixels = input.x_pixels,
         .y_pixels = context.input_source_y(input.y_pixels),
         .field_left_pixels = context.field_left_pixels,
         .field_width_pixels = context.field_width_pixels,
         .hit_radius_pixels = 8.0,
         .note_head_height_pixels = context.environment.controls.cache
                                        .frame.preview_scene_request.note_head_height_pixels,
         .split_stage_gutter_pixels = context.environment.controls.cache
                                          .frame.preview_scene_request.split_stage_gutter_pixels,
         .scope = {.notes = true, .bgm = false, .timing = false, .bga = false}});
    if (!hover || hover->object.kind != editor_selection_object_kind_t::note)
        return "Double-click a note to edit its label.";
    result = dispatch_editor_action(context.environment.document.history, context.state,
                                    select_editor_notes_action_t{{hover->object.id}});
    if (!result)
        return compose_result_status(result, "Note label editor could not be focused.");
    context.environment.controls.cache.frame.focus_note_label_editor = true;
    accepted = "Note label editor focused.";
    return std::nullopt;
}

auto select_compose_bgm_event(const wormedit::ui::compose_input_action_t& input,
                              compose_input_context_t& context,
                              wormedit::editor_interaction_result_t& result,
                              std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    if (input.object_id.value == 0)
        return "BGM event click did not identify an event.";
    const auto mode = context.selection_mode(input.selection_mode);
    if (!mode)
        return "BGM event click used an unknown selection mode.";
    result = dispatch_editor_action(
        context.environment.document.history, context.state,
        select_editor_objects_action_t{
            .objects = {{editor_selection_object_kind_t::bgm_event, input.object_id}},
            .mode = *mode,
            .request_audition = context.environment.commands.preferences.editor_preferences
                                    .audition_on_click});
    accepted = "BGM event selected.";
    return std::nullopt;
}


// One policy for timing pointers: clamp to the viewport, resolve a measure-local row,
// and reject failed snapping. Never silently publish an unsnapped edit.


// The Kiai rows a drag proposes, through the shared span geometry (span_manipulation.h). Edge 2
// creates an area between the press row and the pointer row.


// Length of a speed transition from its begin row to `end_row`, in the event's own clock: beats
// at four per standard measure, or the seconds the timing index spends between the two rows.

// A speed span's begin edge moves the event; its end edge sets the transition length. One undoable
// command per release.

// The recipe a recipe input names, if it still exists in the current chart.

// A recipe's begin edge, end edge, or whole span dragged: the previewed, snapped interval is
// committed as one history command through the core range drag (stale input and the timing lock
// reject there).

// Menu and key commands on one recipe: toggle enabled, materialize into events, or delete.


auto place_virtual_note_from_pointer(const wormedit::ui::compose_input_action_t& input,
                                      compose_input_context_t& context,
                                      std::uint64_t row, wormedit::lane_id_t lane,
                                      wormedit::editor_interaction_result_t& result,
                                      std::string_view& accepted) -> void {
    using namespace wormedit;
    const auto pending = context.state.hold();
    const auto sound = pending ? pending->sound : note_paint_sound(input);
    const auto geometry = compose_stem_geometry(context.environment.document.history, context.state,
                                                context.environment.controls.cache, sound);
    if (pending) {
        auto anchor = pending->anchor_canvas_row;
        if (!anchor) {
            const auto& measures = context.environment.document.history.indices(context.state.chart)->measures;
            if (measures) anchor = measures->row_of(pending->position);
        }
        if (!anchor) {
            result = dispatch_editor_action(context.environment.document.history, context.state,
                                            cancel_editor_gesture_action_t{});
            accepted = "Hold anchor is unavailable; gesture canceled.";
            return;
        }
        result = dispatch_editor_action(
            context.environment.document.history, context.state,
            place_virtual_bms_hold_action_t{*anchor, row, pending->lane, sound, geometry});
        accepted = "Hold gesture released.";
    } else {
        result = dispatch_editor_action(context.environment.document.history, context.state,
                                        place_virtual_bms_tap_action_t{row, lane, sound, geometry});
        accepted = context.state.hold() ? "Hold gesture started; click its end row."
                                              : "Note placed in virtual BMS measure.";
    }
    advance_sound_after_paint_commit(result, sound, result.created_note.has_value());
    audition_created_note(
        context.environment.commands.preferences.editor_preferences.audition_on_click,
        context.environment.document.history, context.state, result);
}

auto finish_virtual_hold_at_authored_row(const wormedit::ui::compose_input_action_t& input,
                                         compose_input_context_t& context,
                                         const wormedit::chart_document_t& chart,
                                         wormedit::local_position_t position, wormedit::lane_id_t lane,
                                         wormedit::editor_interaction_result_t& result,
                                         std::string_view& accepted) -> bool {
    if (!context.state.hold() || !context.state.hold()->anchor_canvas_row) return false;
    const auto& measures = context.environment.document.history.indices(chart.id)->measures;
    const auto* index = measures ? &*measures : nullptr;
    const auto row = index ? (*index).row_of( position) : std::nullopt;
    if (!row) return false;
    place_virtual_note_from_pointer(input, context, *row, lane, result, accepted);
    return true;
}

// A plain click only selects unless the paint tool is active (or a hold is awaiting its end
// click); the Select tool and Timing focus never place notes.
auto pointer_click_places_notes(const compose_input_context_t& context) -> bool {
    if (!wormedit::ui::compose_notes_editable(
            compose_mode_of(context.environment.commands)))
        return false;
    return context.environment.commands.project.compose_gesture.note_paint_mode_active ||
           context.state.hold();
}

auto select_or_place_virtual_pointer(const wormedit::ui::compose_input_action_t& input,
                                  compose_input_context_t& context,
                                  const wormedit::chart_document_t& chart,
                                  const wormedit::editor_interaction_view_model_t& view,
                                  wormedit::editor_area_selection_mode_t mode,
                                  wormedit::editor_interaction_result_t& result,
                                  std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    const auto virtual_hit =
        context.virtual_bms_hit_at(chart, view, input.x_pixels, input.y_pixels);
    if (!virtual_hit)
        return "Click inside an editable lane to select a note or position.";
    if (mode == editor_area_selection_mode_t::replace && pointer_click_places_notes(context)) {
        place_virtual_note_from_pointer(input, context, virtual_hit->first, virtual_hit->second,
                                        result, accepted);
        return std::nullopt;
    }
    const auto built = build_virtual_canvas(chart);
    const auto* canvas = std::get_if<virtual_canvas_t>(&built);
    const auto measure = canvas ? canvas->measure_containing(virtual_hit->first) : std::nullopt;
    if (!measure)
        return "The clicked BMS measure is unavailable.";
    auto candidate = context.state;
    result = dispatch_editor_action(context.environment.document.history, candidate,
                                    select_bms_canvas_measure_action_t{measure->number});
    if (result.accepted) {
        restore_cursor_pose(context.state, capture_cursor_pose(candidate));
        context.state.active_lane = virtual_hit->second;
    }
    accepted = "BMS measure selected.";
    return std::nullopt;
}

auto select_compose_same_sound(const wormedit::ui::compose_input_action_t& input, compose_input_context_t& context,
    wormedit::editor_interaction_result_t& result, std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    const auto* chart = context.chart();
    // This private handler is reached after the per-item boundary without an intervening edit.
    if (!chart) return "Sound selection source is stale.";
    const auto mode = context.selection_mode(input.selection_mode);
    if (!mode) return "Sound selection mode is invalid.";
    auto request = compose_same_sound_request(
        context.environment.document.history.document, *chart, context.state,
        context.environment.commands,
        input.kind == WORM_UI_COMPOSE_INPUT_SELECT_SAME_SOUND_VISIBLE, *mode,
        input.resource_id.value ? std::nullopt : std::optional{input.object_id},
        input.resource_id.value ? std::optional{input.resource_id} : std::nullopt);
    if (const auto* error = std::get_if<std::string>(&request)) return *error;
    result = dispatch_editor_action(context.environment.document.history, context.state,
                                    std::get<select_editor_objects_action_t>(std::move(request)));
    accepted = "Matching sounds selected.";
    return std::nullopt;
}

auto select_compose_pointer_target(const wormedit::ui::compose_input_action_t& input,
                                   compose_input_context_t& context,
                                   wormedit::editor_interaction_result_t& result,
                                   std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    const auto mode = context.selection_mode(input.selection_mode);
    if (!mode) return "Compose pointer selection used an unknown selection mode.";
    const auto* chart = context.chart();
    const auto view = compose_view_for_state(context.environment.document.history, context.state);
    if (!chart || !view)
        return "The selected chart field is no longer available.";
    const auto target = context.hit_target_at(*chart, *view, input.x_pixels, input.y_pixels);
    if (!target)
        return select_or_place_virtual_pointer(input, context, *chart, *view, *mode, result, accepted);
    const auto places_notes = pointer_click_places_notes(context);
    if (*mode == editor_area_selection_mode_t::replace && places_notes &&
        finish_virtual_hold_at_authored_row(input, context, *chart, target->position, target->lane,
                                            result, accepted))
        return std::nullopt;
    context.state.active_lane = target->lane;
    // A click never moves the cursor: it keeps its fixed station and only keys and the
    // transport move it.
    const bool clicked_hold_end = context.state.hold() &&
                                  !context.state.hold()->gesture_source;
    if (*mode == editor_area_selection_mode_t::replace && places_notes &&
        (!target->note || clicked_hold_end)) {
        place_note_from_pointer(input, context, *target, result, accepted);
        return std::nullopt;
    }
    const auto selection =
        target->note
            ? select_editor_objects_action_t{{{editor_selection_object_kind_t::note,
                                               *target->note}},
                                             *mode,
                                             context.environment.commands
                                                 .preferences.editor_preferences.audition_on_click}
            : select_editor_objects_action_t{{}, *mode, false};
    result = dispatch_editor_action(context.environment.document.history, context.state, selection);
    accepted = target->note ? "Note selected." : "Selection cleared.";
    return std::nullopt;
}

auto select_compose_bga_event(const wormedit::ui::compose_input_action_t& input,
                              compose_input_context_t& context,
                              wormedit::editor_interaction_result_t& result,
                              std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    const auto* chart = context.chart();
    const auto mode = context.selection_mode(input.selection_mode);
    if (!chart || !mode || input.object_id.value == 0)
        return "BGA event selection is stale or invalid.";
    if (!context.is_timing_input_current(input))
        return stale_action_message("BGA event selection");
    const auto event = std::ranges::find(chart->bga_events, input.object_id,
                                         &bga_event_t::id);
    if (event == chart->bga_events.end() ||
        !editor_bga_lane_index(event->kind))
        return "That BGA event is no longer available in the event lane.";
    result = dispatch_editor_action(
        context.environment.document.history, context.state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::bga_event, event->id}},
                                       *mode});
    accepted = "BGA event selected.";
    return std::nullopt;
}

auto move_compose_bga_event(const wormedit::ui::compose_input_action_t& input,
                            compose_input_context_t& context,
                            wormedit::editor_interaction_result_t& result,
                            std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    const auto* chart = context.chart();
    const auto view = compose_view_for_state(context.environment.document.history, context.state);
    const auto object = editor_selection_object_t{editor_selection_object_kind_t::bga_event,
                                                   input.object_id};
    if (!chart || !view || input.object_id.value == 0 ||
        std::ranges::find(context.state.selected_objects, object) ==
            context.state.selected_objects.end() || !std::isfinite(input.y_pixels))
        return "Select the current BGA event before moving it.";
    if (!context.is_timing_input_current(input))
        return stale_action_message("BGA event move");
    const auto y = std::clamp(input.y_pixels, 0.0,
                              std::max(0.0, view->viewport_height_pixels - 0.001));
    const auto snap = edit_snap_grid(*chart, context.state);
    const auto position = context.position_at_compose_y_unrestricted(*chart, *view, y);
    const auto target_kind = input.bga_lane_kind_valid || input.bga_lane_kind != visual_event_kind_t::background
        ? std::optional{input.bga_lane_kind} : std::nullopt;
    if (target_kind && (!editor_bga_lane_index(*target_kind) || *target_kind == visual_event_kind_t::video))
        return "Unsupported BGA destination lane.";
    document_command_result_t moved;
    if (position) {
        moved = apply_bga_event_move(context.environment.document.history,
                                     {.chart = chart->id,
                                      .event = object.id,
                                      .position = *position,
                                      .snap = snap,
                                      .bga_kind = target_kind});
    } else if (const auto row = context.virtual_bms_row_at(*chart, *view, y)) {
        moved = apply_virtual_bms_bga_event_move(context.environment.document.history,
                                                 {.chart = chart->id,
                                                  .event = object.id,
                                                  .canvas_row = *row,
                                                  .snap = snap,
                                                  .bga_kind = target_kind});
    } else {
        return "BGA event move has no valid destination row.";
    }
    result.accepted = moved.applied;
    result.document_changed = moved.applied;
    result.diagnostics = moved.diagnostics;
    accepted = "BGA event moved.";
    return std::nullopt;
}

auto move_compose_bookmark(const wormedit::ui::compose_input_action_t& input,
                           compose_input_context_t& context,
                           wormedit::editor_interaction_result_t& result,
                           std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    const auto* chart = context.chart();
    const auto view = compose_view_for_state(context.environment.document.history, context.state);
    if (!chart || !view || input.object_id.value == 0) return "The bookmark move is stale.";
    if (!context.is_timing_input_current(input))
        return stale_action_message("Bookmark move");
    const auto found = std::ranges::find(chart->bookmarks, input.object_id,
                                         &bookmark_t::id);
    if (found == chart->bookmarks.end())
        return "That bookmark is no longer available.";
    const auto* indices = context.environment.document.history.indices(chart->id);
    const auto* index = indices && indices->measures ? &*indices->measures : nullptr;
    const auto row = index ? timing_pointer_row(context, *chart, *view, *index, input.y_pixels)
                           : std::nullopt;
    const auto position = row ? (*index).position_at( *row) : std::nullopt;
    // The destination row, kept under the bookmark's own anchor.
    const auto current = bookmark_edit_value_t::from(*found);
    const bookmark_edit_value_t beat{.label = found->label, .anchor = marker_anchor_t::beat, .position = position};
    const auto destination = !position ? std::nullopt
        : found->anchor == marker_anchor_t::beat ? std::optional{beat}
        : indices->timing.value ? beat.with_anchor(found->anchor, *index, *indices->timing.value) : std::nullopt;
    if (!destination) return "Bookmark move has no valid destination row.";
    if (*destination == current) {
        result.accepted = true;
        accepted = "Bookmark stayed on its row.";
        return std::nullopt;
    }
    const auto moved = apply_marker_edit(
        context.environment.document.history,
        marker_edit_action_t{wormedit::update_edit_t<wormedit::bookmark_edit_value_t>{
            .chart = chart->id, .id = found->id, .value = *destination}});
    result.accepted = moved.applied;
    result.document_changed = moved.applied;
    result.diagnostics = moved.diagnostics;
    accepted = "Bookmark moved.";
    return std::nullopt;
}

auto select_compose_bms_measure(const wormedit::ui::compose_input_action_t& input,
                                compose_input_context_t& context,
                                wormedit::editor_interaction_result_t& result,
                                std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    const auto* chart = context.chart();
    const auto view = compose_view_for_state(context.environment.document.history, context.state);
    if (!chart || !view || chart->source_family != format_family_t::bms ||
        !std::isfinite(input.y_pixels) || input.y_pixels < 0.0 ||
        input.y_pixels >= view->viewport_height_pixels || input.x_pixels < 0.0 ||
        input.x_pixels >= compose_measure_rail_width_pixels)
        return "Click inside a BMS measure number to select its measure.";
    const auto built = build_virtual_canvas(*chart);
    const auto* canvas = std::get_if<virtual_canvas_t>(&built);
    if (!canvas)
        return "The BMS measure canvas is unavailable.";
    const auto exact_row =
        (static_cast<long double>(view->viewport_scroll_pixels) +
         compose_source_y(
             input.y_pixels, view->viewport_height_pixels,
             compose_field_downscroll(
                 *chart, context.environment.commands.preferences.editor_preferences))) *
        chart->divisions_per_standard_measure / view->pixels_per_standard_measure;
    if (!std::isfinite(exact_row) || exact_row < 0.0L ||
        exact_row >= static_cast<long double>(canvas->total_rows))
        return "The measure number is outside #000-#999.";
    const auto row = nearest_row(exact_row, canvas->total_rows, row_clamp_policy_t::upper_only);
    if (!row)
        return "The selected BMS measure is unavailable.";
    const auto measure = canvas->measure_containing(*row);
    if (!measure)
        return "The selected BMS measure is unavailable.";
    result = dispatch_editor_action(context.environment.document.history, context.state,
                                    select_bms_canvas_measure_action_t{measure->number});
    accepted = "BMS measure selected.";
    return std::nullopt;
}


auto select_compose_bar_line(const wormedit::ui::compose_input_action_t& input, compose_input_context_t& context,
                             wormedit::editor_interaction_result_t& result,
                             std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    const auto mode = context.selection_mode(input.selection_mode);
    if (!context.environment.commands.project.compose_view.measure_lane_visible || !mode ||
        input.object_id.value == 0)
        return "Bar line selection is stale or invalid.";
    result = dispatch_editor_action(
        context.environment.document.history, context.state,
        select_editor_objects_action_t{
            .objects = {{editor_selection_object_kind_t::bar_line, input.object_id}},
            .mode = *mode});
    accepted = "Bar line selected.";
    return std::nullopt;
}

// Draw in the measure lane splits the measure at the snapped row and selects the new bar line.
// Every object keeps its row.
auto place_compose_bar_line(const wormedit::ui::compose_input_action_t& input, compose_input_context_t& context,
                            wormedit::editor_interaction_result_t& result,
                            std::string_view& accepted) -> std::optional<std::string> {
    using namespace wormedit;
    auto& history = context.environment.document.history;
    const auto* chart = context.chart();
    const auto view = compose_view_for_state(history, context.state);
    const auto* indices = chart ? history.indices(chart->id) : nullptr;
    if (!context.environment.commands.project.compose_view.measure_lane_visible || !chart || !view ||
        !indices || !indices->measures)
        return "The measure lane is unavailable.";
    const auto row = timing_pointer_row(context, *chart, *view, *indices->measures, input.y_pixels);
    const auto position = row ? indices->measures->position_at(*row) : std::nullopt;
    if (!position) return "Place bar lines inside the chart.";
    if (position->row == 0) return "A bar line is already there.";
    const auto chart_id = chart->id;
    const auto edited = apply_measure_edit(history, split_measure_action_t{chart_id, *position});
    if (!edited)
        return edited.diagnostics.empty() ? "The bar line could not be placed."
                                          : edited.diagnostics.front().message;
    const auto& after = history.indices(chart_id)->measures;
    const auto placed = after ? after->position_at(*row) : std::nullopt;
    result = placed ? dispatch_editor_action(history, context.state,
                          select_editor_objects_action_t{
                              .objects = {{editor_selection_object_kind_t::bar_line,
                                           object_id_t{placed->measure.value}}}})
                    : editor_interaction_result_t{.accepted = true};
    result.document_changed = true;
    accepted = "Bar line placed.";
    return std::nullopt;
}

// Every placement path ends here: the Sounds/BGA dock advances to the next eligible resource.


auto dispatch_compose_undo_redo(const wormedit::ui::compose_input_action_t& input,
                                compose_input_context_t& context) -> compose_input_family_result_t {
    using namespace wormedit;
    const auto undo = input.kind == WORM_UI_COMPOSE_INPUT_UNDO;
    const auto applied = apply_editor_history(context.environment.document.history, context.state, undo);
    const auto changed = applied.changed;
    if (changed) context.environment.document.workspace.selected_chart = context.state.chart;
    const auto status = changed ? (undo ? "Undo applied." : "Redo applied.")
                                : (undo ? "Nothing to undo." : "Nothing to redo.");
    if (!changed)
        return compose_input_family_result_t::continue_batch(
            status, notification_severity_t::info, notification_source_t::edit);
    auto outcome = compose_action_outcome_t::from(status, notification_severity_t::success,
                                                  notification_source_t::edit, applied.document_changed);
    outcome.rebind_failure = "History changed, but workspace rebinding failed.";
    outcome.rebind_feedback_policy = compose_rebind_feedback_policy_t::document_only;
    outcome.is_rebind_severity_diagnostic = false;
    return compose_input_family_result_t::from(std::move(outcome));
}

auto retire_interrupted_compose_input(wormedit::document_history_t& history,
    wormedit::editor_interaction_state_t& state, wormedit::viewport_input_controller_t& viewport,
    wormedit::editor_navigation_input_controller_t& navigation,
    application_command_state_t& application, compose_scene_cache_t& cache)
    -> wormedit::editor_interaction_result_t {
    viewport.focus_lost();
    navigation.focus_lost();
    cache.clear_beat_fit_capture();
    cache.timing.offset_fit_drag.reset();
    application.project.compose_gesture.bga_draw_stroke.reset();
    return wormedit::dispatch_editor_action(history, state, wormedit::cancel_editor_gesture_action_t{});
}

auto cancel_compose_gesture(compose_input_context_t& context,
                            wormedit::editor_interaction_result_t& result,
                            std::string_view& accepted) -> compose_input_family_result_t {
    result = retire_interrupted_compose_input(context.environment.document.history, context.state,
                                              context.environment.controls.viewport,
                                              context.environment.controls.navigation,
                                              context.environment.commands,
                                              context.environment.controls.cache);
    if (context.ui_action.input.compose_input_ownership == 1)
        context.environment.controls.navigation.modal_opened();
    else if (context.ui_action.input.compose_input_ownership == 2)
        context.environment.controls.navigation.text_input_started();
    accepted = "Compose gesture canceled.";
    return compose_input_family_result_t::continue_with_result();
}

auto compose_input_rejection(std::string message,
    const wormedit::editor_interaction_result_t& result) -> compose_input_family_result_t {
    return compose_input_family_result_t::stop_with_feedback(
        std::move(message),
        result.diagnostics.empty() ? wormedit::notification_severity_t::warning
                                   : to_notification_severity(result.diagnostics.front().severity),
        wormedit::notification_source_t::input);
}

auto set_compose_bga_lane_visibility_input(const wormedit::ui::compose_input_action_t& input,
                                           compose_input_context_t& context,
                                           wormedit::editor_interaction_result_t& result,
                                           std::string_view& accepted) -> compose_input_family_result_t {
    if (context.gesture_active)
        return compose_input_rejection("Finish or cancel the active gesture before changing BGA lane visibility.", result);
    const auto lane = wormedit::editor_bga_lane_index(input.bga_lane_kind);
    if (!lane || input.bga_lane_kind == wormedit::visual_event_kind_t::video)
        return compose_input_rejection("Unsupported BGA lane kind.", result);
    const auto bit = static_cast<std::uint8_t>(1U << *lane);
    const bool show = input.kind == WORM_UI_COMPOSE_INPUT_BGA_LANE_REVEAL;
    if (show) {
        context.state.bga_revealed_lane_mask |= bit;
        context.state.bga_hidden_lane_mask &= static_cast<std::uint8_t>(~bit);
        context.state.bga_lane_visible = true;
    } else {
        context.state.bga_hidden_lane_mask |= bit;
    }
    result.accepted = true;
    accepted = show ? "BGA lane shown." : "BGA lane hidden.";
    return compose_input_family_result_t::continue_with_result();
}

// Kiai area and SV recipe inputs from the timing lanes, and song-preview span drags.
// Returns nothing for any other input.
auto dispatch_timing_lane_area_input(const wormedit::ui::compose_input_action_t& input,
                                     compose_input_context_t& context,
                                     wormedit::editor_interaction_result_t& result,
                                     std::string_view& accepted)
    -> std::optional<compose_input_family_result_t> {
    switch (input.kind) {
    case WORM_UI_COMPOSE_INPUT_KIAI_SPAN_SELECT:
        context.environment.commands.project.timing_recipe.kiai_selected_head = input.object_id.value;
        result.accepted = true;
        accepted = input.object_id.value != 0 ? "Kiai area selected." : "Kiai selection cleared.";
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_KIAI_SPAN_EDIT:
        if (const auto error = edit_compose_kiai_span(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_SPEED_SPAN_EDIT:
        if (const auto error = edit_compose_speed_span(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_PREVIEW_SPAN_EDIT:
        if (const auto error = edit_compose_preview_span(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_EXPORT_CUT_SPAN_EDIT:
        if (const auto error = edit_compose_export_cut_span(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_RECIPE_SELECT:
        if (context.environment.commands.project.timing_recipe.recipe_selected != input.object_id.value)
            context.environment.commands.project.timing_recipe.recipe_preview.reset();
        context.environment.commands.project.timing_recipe.recipe_selected = input.object_id.value;
        result.accepted = true;
        accepted = input.object_id.value != 0 ? "SV recipe selected." : "SV recipe selection cleared.";
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_RECIPE_RANGE_EDIT:
        if (const auto error = edit_compose_recipe_range(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_RECIPE_COMMAND: {
        const auto* command = context.admitted<admitted_recipe_command_t>();
        if (!command)
            return compose_input_rejection(std::string{unsupported_compose_selector_message}, result);
        if (const auto error = run_compose_recipe_command(
                input.object_id.value, command->command, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    }
    default:
        return std::nullopt;
    }
}

auto dispatch_compose_bga_input(const wormedit::ui::compose_input_action_t& input,
                                compose_input_context_t& context,
                                wormedit::editor_interaction_result_t& result,
                                std::string_view& accepted)
    -> std::optional<compose_input_family_result_t> {
    switch (input.kind) {
    case WORM_UI_COMPOSE_INPUT_BGA_EVENT_CLICK:
        if (const auto error = select_compose_bga_event(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_BGA_EVENT_MOVE:
        if (const auto error = move_compose_bga_event(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_BGA_LANE_REVEAL:
    case WORM_UI_COMPOSE_INPUT_BGA_LANE_HIDE:
        return set_compose_bga_lane_visibility_input(input, context, result, accepted);
    default: return std::nullopt;
    }
}

auto dispatch_measure_lane_input(const wormedit::ui::compose_input_action_t& input, compose_input_context_t& context,
                                 wormedit::editor_interaction_result_t& result, std::string_view& accepted)
    -> std::optional<compose_input_family_result_t> {
    using handler_t = std::optional<std::string> (*)(const wormedit::ui::compose_input_action_t&, compose_input_context_t&,
                                                     wormedit::editor_interaction_result_t&, std::string_view&);
    handler_t handler = nullptr;
    if (input.kind == WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT) handler = select_compose_bar_line;
    if (input.kind == WORM_UI_COMPOSE_INPUT_BAR_LINE_PLACE) handler = place_compose_bar_line;
    if (handler == nullptr) return std::nullopt;
    if (const auto error = handler(input, context, result, accepted))
        return compose_input_rejection(*error, result);
    return compose_input_family_result_t::continue_with_result();
}

// Inputs from the lanes beside the note field: BGA events and bar lines.
auto dispatch_object_lane_input(const wormedit::ui::compose_input_action_t& input, compose_input_context_t& context,
                                wormedit::editor_interaction_result_t& result, std::string_view& accepted)
    -> std::optional<compose_input_family_result_t> {
    if (auto handled = dispatch_compose_bga_input(input, context, result, accepted)) return handled;
    return dispatch_measure_lane_input(input, context, result, accepted);
}

auto dispatch_unhandled_compose_input(const wormedit::ui::compose_input_action_t& input,
                                      compose_input_context_t& context,
                                      wormedit::editor_interaction_result_t& result,
                                      std::string_view& accepted) -> compose_input_family_result_t {
    if (auto status = dispatch_compose_offset_fit_input(input, context))
        return std::move(*status);
    if (auto status = dispatch_compose_beat_fit_input(
            input, context.environment.document.history, context.environment.document.workspace,
            context.state, context.environment.commands, context.environment.controls.cache,
            context.input_chart))
        return std::move(*status);
    if (auto handled = dispatch_timing_lane_area_input(input, context, result, accepted))
        return std::move(*handled);
    if (auto handled = dispatch_object_lane_input(input, context, result, accepted))
        return std::move(*handled);
    switch (input.kind) {
    case WORM_UI_COMPOSE_INPUT_WAVEFORM_OVERVIEW_CLICK:
        if (auto error = click_compose_waveform(input, context, result, accepted))
            return std::move(*error);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_WAVEFORM_OVERVIEW_SEEK:
        if (auto error = seek_compose_waveform(input, context, result, accepted))
            return std::move(*error);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_NOTE_DOUBLE_CLICK:
        if (const auto error = focus_compose_note_label(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_BGM_EVENT_CLICK:
        if (const auto error = select_compose_bgm_event(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_TIMING_MARKER_SELECT:
        if (const auto error = select_compose_timing_marker(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_TIMING_GROUP_MOVE:
        if (const auto error = move_compose_timing_selection(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_BOOKMARK_MOVE:
        if (const auto error = move_compose_bookmark(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_SELECT_SAME_SOUND_VISIBLE:
    case WORM_UI_COMPOSE_INPUT_SELECT_SAME_SOUND_CHART:
        if (const auto error = select_compose_same_sound(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_POINTER_CLICK:
        if (const auto error = select_compose_pointer_target(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_MEASURE_SELECT:
        if (const auto error = select_compose_bms_measure(input, context, result, accepted))
            return compose_input_rejection(*error, result);
        return compose_input_family_result_t::continue_with_result();
    case WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE:
    case WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_REPLACE:
        return dispatch_resource_pointer(input, context, result, accepted);
    case WORM_UI_COMPOSE_INPUT_UNDO:
    case WORM_UI_COMPOSE_INPUT_REDO:
        return dispatch_compose_undo_redo(input, context);
    case WORM_UI_COMPOSE_INPUT_CANCEL_GESTURE:
        return cancel_compose_gesture(context, result, accepted);
    case WORM_UI_COMPOSE_INPUT_NONE:
    default:
        return {};
    }
}

// Inputs that create, move, or reassign notes; Timing focus rejects them.
auto compose_input_edits_notes(WormUiComposeInputKind kind) -> bool {
    switch (kind) {
    case WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_BEGIN:
    case WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_UPDATE:
    case WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_RELEASE:
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN:
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE:
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE:
    case WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_BEGIN:
    case WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_UPDATE:
    case WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_RELEASE:
    case WORM_UI_COMPOSE_INPUT_NOTE_MOVE_BEGIN:
    case WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE:
    case WORM_UI_COMPOSE_INPUT_NOTE_MOVE_RELEASE:
    case WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS:
    case WORM_UI_COMPOSE_INPUT_ALT_POINTER_BEGIN:
    case WORM_UI_COMPOSE_INPUT_ALT_POINTER_UPDATE:
    case WORM_UI_COMPOSE_INPUT_ALT_POINTER_RELEASE:
    case WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE:
    case WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_REPLACE:
    case WORM_UI_COMPOSE_INPUT_BMSON_PACKED_DRAW:
    case WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE:
    case WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART:
    case WORM_UI_COMPOSE_INPUT_BGM_MOVE_TO_LANE:
        return true;
    default:
        return false;
    }
}

auto compose_input_notification_source(WormUiComposeInputKind kind)
    -> wormedit::notification_source_t {
    using namespace wormedit;
    if (compose_input_edits_notes(kind) ||
        kind == WORM_UI_COMPOSE_INPUT_BAR_LINE_MOVE_BEGIN ||
        kind == WORM_UI_COMPOSE_INPUT_BAR_LINE_MOVE_UPDATE ||
        kind == WORM_UI_COMPOSE_INPUT_BAR_LINE_MOVE_RELEASE ||
        kind == WORM_UI_COMPOSE_INPUT_DELETE_SELECTION ||
        kind == WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_BEGIN ||
        kind == WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_UPDATE ||
        kind == WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_RELEASE ||
        kind == WORM_UI_COMPOSE_INPUT_BMSON_ASSIGN_DRAFT_TO_ACTIVE_LANE ||
        kind == WORM_UI_COMPOSE_INPUT_BMSON_ASSIGN_DRAFT_TO_BGM ||
        kind == WORM_UI_COMPOSE_INPUT_BMSON_TOGGLE_DRAFT_RESTART ||
        kind == WORM_UI_COMPOSE_INPUT_BMSON_REMOVE_DRAFT ||
        kind == WORM_UI_COMPOSE_INPUT_BMSON_RESTART_TOGGLE ||
        kind == WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE ||
        kind == WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART ||
        kind == WORM_UI_COMPOSE_INPUT_UNDO || kind == WORM_UI_COMPOSE_INPUT_REDO ||
        kind == WORM_UI_COMPOSE_INPUT_PASTE_COMMIT || kind == WORM_UI_COMPOSE_INPUT_BAR_LINE_PLACE ||
        kind == WORM_UI_COMPOSE_INPUT_KIAI_SPAN_EDIT ||
        kind == WORM_UI_COMPOSE_INPUT_PREVIEW_SPAN_EDIT ||
        kind == WORM_UI_COMPOSE_INPUT_EXPORT_CUT_SPAN_EDIT ||
        kind == WORM_UI_COMPOSE_INPUT_SPEED_SPAN_EDIT ||
        kind == WORM_UI_COMPOSE_INPUT_RECIPE_RANGE_EDIT ||
        kind == WORM_UI_COMPOSE_INPUT_RECIPE_COMMAND)
        return notification_source_t::edit;
    return notification_source_t::input;
}

auto input_result_severity(const wormedit::ui::compose_input_action_t& input,
                           const wormedit::editor_interaction_result_t& result)
    -> wormedit::notification_severity_t {
    using namespace wormedit;
    if (!result.accepted)
        return result.diagnostics.empty()
                   ? notification_severity_t::warning
                   : to_notification_severity(result.diagnostics.front().severity);
    if (input.kind == WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_BACKWARD ||
        input.kind == WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_FORWARD ||
        input.kind == WORM_UI_COMPOSE_INPUT_ARM_NOTE_KIND)
        return notification_severity_t::hint;
    if (result.document_changed) return notification_severity_t::success;
    switch (input.kind) {
    case WORM_UI_COMPOSE_INPUT_DELETE_SELECTION:
    case WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE:
    case WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_REPLACE:
    case WORM_UI_COMPOSE_INPUT_KIAI_SPAN_EDIT:
    case WORM_UI_COMPOSE_INPUT_PREVIEW_SPAN_EDIT:
    case WORM_UI_COMPOSE_INPUT_EXPORT_CUT_SPAN_EDIT:
    case WORM_UI_COMPOSE_INPUT_SPEED_SPAN_EDIT:
    case WORM_UI_COMPOSE_INPUT_RECIPE_RANGE_EDIT:
    case WORM_UI_COMPOSE_INPUT_RECIPE_COMMAND:
        return notification_severity_t::info;
    default: return notification_severity_t::hint;
    }
}

// Explicit note/BGM conversion and the drop of BGM events on the playfield.
auto dispatch_note_to_bgm_input(const wormedit::ui::compose_input_action_t& input, compose_input_context_t& context,
                                wormedit::editor_interaction_result_t& result, std::string_view& accepted)
    -> std::optional<compose_input_family_result_t> {
    if (input.kind == WORM_UI_COMPOSE_INPUT_BGM_MOVE_TO_LANE) {
        // A drop on the playfield assigns the selected objects through the shared core action.
        const auto dragged = input.object_id.value != 0 ? std::optional<wormedit::object_id_t>{input.object_id}
                                                  : std::nullopt;
        // The per-item boundary precedes this private drop handler without an edit.
        if (input.lane_id.value == 0) return std::nullopt;
        const auto outcome = wormedit::sys::move_selected_bgm_to_lane(
            context.environment.document.history, context.state, input.lane_id,
            dragged, input.successive);
        if (!outcome.payload.handled) return std::nullopt;
        result.accepted = outcome.command.applied;
        result.document_changed = outcome.command.applied;
        result.diagnostics = outcome.command.diagnostics;
        accepted = outcome.command.applied
            ? (input.successive ? "Next selected object assigned to lane."
                                : "BGM events moved to the lane.")
            : "The selected objects could not move to that lane.";
        return compose_input_family_result_t::continue_with_result();
    }
    return std::nullopt;
}

// A lane key at a cursor inside a Warp would place a playable head in skipped rows. Holds that
// started earlier may still end there. In Select, a key on a selection only reassigns lanes.
auto lane_key_places_inside_warp(const wormedit::ui::compose_input_action_t& input,
                                 const compose_input_context_t& context) -> bool {
    const auto& state = context.state;
    const auto press = input.kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS;
    if ((!press && input.kind != WORM_UI_COMPOSE_INPUT_LANE_KEY_RELEASE) ||
        !context.environment.controls.cache.timing.dead_spans || !context.input_chart ||
        state.virtual_bms_cursor_row)
        return false;
    const auto selected = !context.environment.commands.project.compose_gesture.note_paint_mode_active &&
        (!state.selected_notes.empty() || !state.selected_objects.empty());
    const auto pending = state.hold() || !state.additional_keyboard_holds().empty();
    if (press ? selected : pending) return false;
    const auto& measures = context.environment.document.history.indices(context.input_chart->id)->measures;
    const auto* index = measures ? &*measures : nullptr;
    const auto row = index ? (*index).row_of( state.cursor) : std::nullopt;
    return row && wormedit::is_head_blocked_by_warp(*context.input_chart, *index, *row,
                                                    state.armed_note_kind);
}

// Ctrl held during a drag turns Y-lock on for that one input; the toolbar setting comes back after.
class held_y_lock_t {
public:
    held_y_lock_t(wormedit::editor_interaction_state_t& state, bool held) : state_(state), saved_(state.y_lock) {
        state_.y_lock = saved_ || held;
    }
    held_y_lock_t(const held_y_lock_t&) = delete;
    auto operator=(const held_y_lock_t&) -> held_y_lock_t& = delete;
    ~held_y_lock_t() { state_.y_lock = saved_; }
private:
    wormedit::editor_interaction_state_t& state_;
    bool saved_;
};

auto dispatch_compose_input_families(const wormedit::ui::compose_input_action_t& input,
                                     compose_input_context_t& context,
                                     wormedit::editor_interaction_result_t& result,
                                     std::string_view& accepted) -> compose_input_family_result_t {
    const held_y_lock_t held_y_lock{context.state, input.move_y_lock_held};
    if (compose_input_edits_notes(input.kind) &&
        !wormedit::ui::compose_notes_editable(
            compose_mode_of(context.environment.commands)))
        return compose_input_family_result_t::continue_batch(
            "Note editing is unavailable in Timing focus.");
    if (lane_key_places_inside_warp(input, context))
        return compose_input_family_result_t::stop_with_feedback("Notes cannot be placed inside a Warp.",
            wormedit::notification_severity_t::warning, wormedit::notification_source_t::input);
    if (const auto to_bgm = dispatch_note_to_bgm_input(input, context, result, accepted))
        return *to_bgm;
    // Legacy compatibility input: no UI emits it; never build a second Delete request.
    if (input.kind == WORM_UI_COMPOSE_INPUT_DELETE_SELECTION) {
        result = wormedit::delete_selection_all(
            context.environment.document.history, context.state,
            {.kiai_head =
                 wormedit::object_id_t{
                     context.environment.commands.project.timing_recipe.kiai_selected_head},
             .recipe =
                 wormedit::recipe_id_t{
                     context.environment.commands.project.timing_recipe.recipe_selected},
             .timing_locked = context.environment.commands.project.timing_recipe.timing_locked});
        if (result.document_changed) {
            context.environment.commands.project.timing_recipe.kiai_selected_head = 0;
            context.environment.commands.project.timing_recipe.recipe_selected = 0;
        }
        accepted = result.document_changed ? "Selection deleted." : "No object at the cursor.";
        return compose_input_family_result_t::continue_with_result();
    }
    auto keyboard = dispatch_compose_keyboard_input(
        input, context.environment.document.history, context.environment.document.workspace,
        context.state, context.environment.controls.navigation, context.environment.commands,
        result, accepted, context.notifications, context.environment.controls.cache);
    if (keyboard.is_handled())
        return keyboard;
    switch (input.kind) {
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN:
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE:
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE:
        return dispatch_note_paint_gesture(input, context, result, accepted);
    default: break;
    }
    const auto position = [&context](const auto& chart, const auto& view, double y) {
        return context.position_at_compose_y(chart, view, y);
    };
    const auto virtual_row = [&context](const auto& chart, const auto& view, double y) {
        return context.virtual_bms_row_at(chart, view, y);
    };
    auto bmson =
        dispatch_bmson_compose_input(context.ui_action, input, context.environment, context.state,
                                     context.gesture_active, position, virtual_row);
    if (bmson.is_handled())
        return bmson;
    const auto hit_target = [&context, &input](const auto& chart, const auto& view, double x, double y) {
        return context.note_move_hit_target_at(input.kind, chart, view, x, y);
    };
    const auto bgm_event_at = [&context](double x,
                                         double y) -> std::optional<wormedit::object_id_t> {
        const auto& scene = context.environment.controls.cache.scene.scene_window.scene;
        if (!scene)
            return std::nullopt;
        for (auto event = scene->bgm_events.rbegin(); event != scene->bgm_events.rend(); ++event) {
            const auto& bounds = event->bounds;
            if (x >= bounds.left && x <= bounds.right && y >= bounds.top && y <= bounds.bottom)
                return event->event;
        }
        return std::nullopt;
    };
    auto paint_mode = wormedit::semantic_layer_paint_mode_t::add;
    if (input.kind == WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_BEGIN) {
        const auto* paint = context.admitted<admitted_semantic_layer_paint_t>();
        if (!paint)
            return compose_input_rejection(std::string{unsupported_compose_selector_message}, result);
        paint_mode = paint->mode;
    }
    auto gesture = dispatch_compose_gesture_input(input, context.environment, context.state, result,
        accepted, hit_target, bgm_event_at, position, paint_mode);
    if (gesture.is_handled())
        return gesture;
    const auto selection_mode = [&context](WormUiComposeSelectionMode mode) {
        return context.selection_mode(mode);
    };
    const auto source_y = [&context](double y) { return context.input_source_y(y); };
    auto selection = dispatch_compose_selection_input(
        input, context.environment.document.history, context.state, result, accepted,
        selection_mode, source_y, context.field_left_pixels, context.field_width_pixels,
        context.environment.controls.cache.scene.area_object_geometry);
    return selection;
}

auto dispatch_compose_paste_input(const wormedit::ui::compose_input_action_t& input,
                                  compose_input_context_t& context)
    -> std::optional<compose_input_family_result_t> {
    auto& application = context.environment.commands;
    if (input.kind == WORM_UI_COMPOSE_INPUT_PASTE_CANCEL) {
        application.project.clipboard.paste_session.reset();
        return compose_input_family_result_t::stop_with_feedback("Paste preview cancelled.",
            wormedit::notification_severity_t::hint, wormedit::notification_source_t::input);
    }
    if (input.kind == WORM_UI_COMPOSE_INPUT_PASTE_COMMIT) {
        std::string status;
        auto severity = wormedit::notification_severity_t::warning;
        const auto committed = application.project.clipboard.apply(
            context.environment.document.history, context.state, status, &severity);
        auto outcome = compose_action_outcome_t::from(
            std::move(status), severity, wormedit::notification_source_t::edit, committed);
        outcome.rebind_failure = "Compose edit applied, but workspace rebinding failed.";
        outcome.is_rebind_severity_diagnostic = false;
        outcome.is_message_retained_on_rebind_failure = true;
        return compose_input_family_result_t::from(std::move(outcome));
    }

    if (input.kind != WORM_UI_COMPOSE_INPUT_PASTE_UPDATE) return std::nullopt;
    if (!application.project.clipboard.paste_session || !context.input_chart)
        return compose_input_family_result_t::continue_batch({});
    const auto view = compose_view_for_state(context.environment.document.history, context.state);
    if (!view)
        return compose_input_family_result_t::stop_with_feedback(
            "The paste field is unavailable.", wormedit::notification_severity_t::warning,
            wormedit::notification_source_t::edit);
    const auto raw = context.position_at_compose_y(*context.input_chart, *view, input.y_pixels);
    const auto position = raw ? wormedit::resolve_resource_placement_position(
        *context.input_chart, *raw,
        edit_snap_grid(*context.input_chart, context.state)) : std::nullopt;
    if (!position) {
        application.project.clipboard.paste_session->anchor_available = false;
        application.project.clipboard.paste_session->anchor_error = "The paste anchor is outside the chart.";
        return compose_input_family_result_t::stop_with_feedback(
            application.project.clipboard.paste_session->anchor_error, wormedit::notification_severity_t::warning,
            wormedit::notification_source_t::edit);
    }
    application.project.clipboard.paste_session->anchor_available = true;
    application.project.clipboard.paste_session->pointer_cursor = context.state.cursor;
    (void)application.project.clipboard.revise(
        context.environment.document.history, context.state.chart, *position);
    return compose_input_family_result_t::continue_batch({});
}

auto bga_draw_row(const wormedit::ui::compose_input_action_t& input, const compose_input_context_t& context,
    const wormedit::chart_document_t& chart, const wormedit::measure_index_t& index)
    -> std::optional<uint64_t> {
    const auto inspected = wormedit::inspect_editor_interaction(
        context.environment.document.history, context.state,
        {chart.id, context.environment.document.history.document.revision, &index});
    const auto* view = std::get_if<wormedit::editor_interaction_view_model_t>(&inspected);
    if (!view) return std::nullopt;
    const auto raw = wormedit::editor_position_at_y_pixels(chart, index, *view,
        context.input_source_y(input.y_pixels));
    const auto position = raw ? wormedit::snap_position(chart, index, *raw,
        wormedit::edit_snap_grid(chart, context.state)) : std::nullopt;
    return position ? (index).row_of( *position) : std::nullopt;
}

auto begin_bga_draw(const wormedit::ui::compose_input_action_t& input, compose_input_context_t& context,
    const wormedit::chart_document_t& chart, bool erase) -> bool {
    auto& pending = context.environment.commands.project.compose_gesture.bga_draw_stroke;
    pending.reset();
    auto proposed = application_command_state_t::bga_draw_stroke_t::propose(
        input, context, chart, erase);
    pending = std::move(proposed.value);
    return pending.has_value();
}

auto apply_bgm_draw_stroke(wormedit::document_command_transaction_t& transaction,
    const application_command_state_t::bga_draw_stroke_proposal_t& stroke, uint64_t lane)
    -> wormedit::document_command_result_t {
    std::vector<wormedit::local_position_t> positions;
    positions.reserve(stroke.payload.targets.size());
    for (const auto& target : stroke.payload.targets) positions.push_back(target.position);
    return wormedit::apply_bgm_stroke(transaction,
                                      stroke.stamp.chart, wormedit::object_id_t{lane}, stroke.payload.resource,
                                      positions, stroke.payload.erase);
}

auto apply_bga_draw_stroke(wormedit::document_command_transaction_t& transaction,
    const application_command_state_t::bga_draw_stroke_proposal_t& stroke)
    -> wormedit::document_command_result_t {
    return wormedit::apply_bga_stroke(transaction, stroke.stamp.chart,
                                     stroke.payload.resource, stroke.payload.targets, stroke.payload.erase);
}

auto apply_bga_draw(const wormedit::ui::compose_input_action_t& input, compose_input_context_t& context,
    wormedit::editor_interaction_result_t& result, wormedit::document_command_transaction_t& transaction) -> void {
    auto& pending = context.environment.commands.project.compose_gesture.bga_draw_stroke;
    auto stroke = std::move(*pending);
    pending.reset();
    const auto bgm = input.resource_role == wormedit::resource_role_t::bgm;
    const auto applied = bgm ? apply_bgm_draw_stroke(transaction, stroke, input.lane_id.value)
                             : apply_bga_draw_stroke(transaction, stroke);
    result.accepted = applied.applied || applied.diagnostics.empty();
    result.document_changed = applied.applied;
    result.diagnostics = applied.diagnostics;
    // The input boundary finishes every committed stroke, including retained BMSON channels.
    if (applied.applied && stroke.payload.resource && !stroke.payload.erase && !bgm)
        advance_dock_after_placement(context.environment.document.history.document, *stroke.payload.resource,
                                     wormedit::resource_role_t::bga);
}

auto bga_draw_stop(std::string_view text)
    -> compose_input_family_result_t {
    return compose_input_family_result_t::stop_with_feedback(std::string{text},
        wormedit::notification_severity_t::warning, wormedit::notification_source_t::edit);
}

auto begin_bga_draw_transaction(compose_input_context_t& context,
    const application_command_state_t::bga_draw_stroke_proposal_t& stroke, bool beginning, bool bgm)
    -> wormedit::document_command_transaction_t {
    if (beginning)
        return wormedit::document_command_transaction_t(context.environment.document.history);
    return stroke.transaction(context.environment.document.history, bgm ? "BGM Draw stroke" : "BGA Draw stroke",
        wormedit::document_identity_policy_t::revision_only);
}

auto dispatch_bga_draw_input(const wormedit::ui::compose_input_action_t& input,
    compose_input_context_t& context, wormedit::editor_interaction_result_t& result,
    std::string_view& accepted) -> std::optional<compose_input_family_result_t> {
    auto& pending = context.environment.commands.project.compose_gesture.bga_draw_stroke;
    if (input.kind == WORM_UI_COMPOSE_INPUT_CANCEL_GESTURE) {
        pending.reset();
        return std::nullopt;
    }
    const auto stroke_input = input.kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN ||
        input.kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE ||
        input.kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE;
    const auto bgm = input.resource_role == wormedit::resource_role_t::bgm;
    if (!stroke_input || (input.resource_role != wormedit::resource_role_t::bga && !bgm))
        return std::nullopt;
    const auto* paint = context.admitted<admitted_bga_draw_t>();
    if (!paint)
        return compose_input_rejection(std::string{unsupported_compose_selector_message}, result);
    const auto* chart = context.chart();
    const auto beginning = input.kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN;
    if (!chart || !context.environment.commands.project.compose_gesture.note_paint_mode_active ||
        !wormedit::ui::compose_notes_editable(
            compose_mode_of(context.environment.commands)) ||
        (beginning && !begin_bga_draw(input, context, *chart, paint->erase))) {
        pending.reset();
        return bga_draw_stop(bgm ? "BGM Draw source, chart or tool is unavailable."
                                          : "BGA Draw source, chart or tool is unavailable.");
    }
    if (!pending || pending->stamp.chart != context.state.chart) {
        pending.reset();
        return bga_draw_stop(bgm ? "Begin a new BGM Draw stroke."
                                          : "Begin a new BGA Draw stroke.");
    }
    auto transaction = begin_bga_draw_transaction(context, *pending, beginning, bgm);
    if (!transaction.is_ready()) {
        pending.reset();
        return bga_draw_stop(transaction.outcome().diagnostics.front().message);
    }
    const auto row = bga_draw_row(input, context, *chart, pending->payload.geometry);
    auto revised = pending->revise(input, *chart, context.state, row, beginning);
    if (!revised.value) {
        pending.reset();
        return bga_draw_stop(bgm ? "BGM Draw requires a valid lane and at most 50,000 targets."
                                          : "BGA Draw requires a valid lane and at most 50,000 targets.");
    }
    pending = std::move(revised.value);
    result.accepted = true;
    accepted = bgm ? "BGM Draw stroke preview updated." : "BGA Draw stroke preview updated.";
    if (input.kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE) {
        apply_bga_draw(input, context, result, transaction);
        accepted = bgm ? "BGM Draw stroke committed." : "BGA Draw stroke committed.";
    }
    return compose_input_family_result_t::continue_with_result();
}

auto select_lane_key_without_selection(const wormedit::ui::compose_input_action_t& input,
                                      const compose_input_context_t& context) -> bool {
    if (input.kind != WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS ||
        context.environment.commands.project.compose_gesture.note_paint_mode_active)
        return false;
    const auto& state = context.state;
    return state.selected_notes.empty() &&
        std::ranges::none_of(state.selected_objects, [](const auto& object) {
            return object.kind == wormedit::editor_selection_object_kind_t::note ||
                   object.kind == wormedit::editor_selection_object_kind_t::bgm_event;
        });
}

auto dispatch_compose_input_event(const wormedit::ui::compose_input_action_t& input,
                                  compose_input_context_t& context,
                                  wormedit::editor_interaction_result_t& result,
                                  std::string_view& accepted) -> compose_input_family_result_t {
    const auto selector = admit_compose_input_selector(input);
    if (!selector)
        return compose_input_family_result_t::stop_with_feedback(
            std::string{selector.error()},
            wormedit::notification_severity_t::warning, wormedit::notification_source_t::input);
    struct selector_scope_t {
        compose_input_context_t& context;
        std::optional<admitted_compose_selector_t> previous;
        ~selector_scope_t() { context.admitted_selector = std::move(previous); }
    } selector_scope{context, context.admitted_selector};
    context.admitted_selector = selector.value();
    if (select_lane_key_without_selection(input, context))
        return compose_input_family_result_t::continue_batch({});
    if (auto draw = dispatch_bga_draw_input(input, context, result, accepted))
        return std::move(*draw);
    if (input.kind == WORM_UI_COMPOSE_INPUT_DRAW_SOURCE) {
        const auto* source = context.admitted<admitted_draw_source_t>();
        if (!source)
            return compose_input_rejection(std::string{unsupported_compose_selector_message}, result);
        context.environment.commands.project.compose_gesture.draw_source_kind =
            !source->role ? 0 : *source->role == wormedit::resource_role_t::sample ? 1 : 2;
        context.environment.commands.project.compose_gesture.draw_source_id = source->resource.value;
        result.accepted = true;
        accepted = "Draw source selected.";
        return compose_input_family_result_t::continue_with_result();
    }
    if (auto pasted = dispatch_compose_paste_input(input, context))
        return std::move(*pasted);
    auto family = dispatch_compose_input_families(input, context, result, accepted);
    if (family.is_handled())
        return family;
    return dispatch_unhandled_compose_input(input, context, result, accepted);
}

auto pointer_placement_keeps_cursor(const wormedit::ui::compose_input_action_t& input,
                                   const wormedit::editor_interaction_result_t& result) -> bool {
    if (!result.accepted) return false;
    switch (input.kind) {
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN:
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE:
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE:
        return true;
    case WORM_UI_COMPOSE_INPUT_POINTER_CLICK:
        return result.document_changed;
    case WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE:
    case WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_REPLACE:
        return input.resource_role == wormedit::resource_role_t::sample;
    default: return false;
    }
}

void restore_pointer_placement_cursor(compose_input_context_t& context,
                                     const wormedit::cursor_pose_t& cursor,
                                     wormedit::editor_interaction_result_t& result) {
    wormedit::restore_cursor_pose(context.state, cursor);
    if (result.view) {
        const auto view = compose_view_for_state(context.environment.document.history, context.state);
        if (view) result.view = *view;
    }
}

auto process_compose_input_result(const wormedit::ui::compose_input_action_t& input,
                                  compose_input_context_t& context,
                                  compose_input_family_result_t&& dispatched,
                                  wormedit::editor_interaction_result_t& result,
                                  std::string_view accepted) -> compose_input_step_t {
    using namespace wormedit;
    if (!dispatched.is_handled())
        return {};
    if (!dispatched.has_editor_result()) {
        auto outcome = std::move(dispatched.outcome);
        if (outcome.source == notification_source_t::input &&
            outcome.severity != notification_severity_t::hint)
            outcome.source = compose_input_notification_source(input.kind);
        const auto stop = dispatched.is_stopping_batch();
        const auto mutated = outcome.mutated;
        auto finished = finish_compose_action(context.environment.document,
                                              context.notifications ? *context.notifications
                                                                    : notification_sink_t::muted(),
                                              std::move(outcome));
        return {.handled = true,
                .stop = stop || (mutated && !finished.accepted),
                .status = std::move(finished.message)};
    }
    auto status = compose_result_status(result, accepted);
    if (input.kind == WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE && result.accepted &&
        result.diagnostics.empty() && !result.document_changed)
        return {.handled = true, .status = std::move(status)};
    const auto severity = input_result_severity(input, result);
    auto outcome = compose_action_outcome_t::from(
        std::move(status), severity,
        result.document_changed                     ? notification_source_t::edit
        : severity == notification_severity_t::hint ? notification_source_t::input
                                                    : compose_input_notification_source(input.kind),
        result.accepted && result.document_changed, result.accepted);
    outcome.diagnostics = std::move(result.diagnostics);
    outcome.rebind_failure = "Compose edit applied, but workspace rebinding failed.";
    outcome.is_rebind_severity_diagnostic = false;
    if (result.accepted && result.audition.has_value())
        outcome.audition = std::move(result.audition);
    const auto mutated = outcome.mutated;
    auto finished = finish_compose_action(context.environment.document,
                                          context.notifications ? *context.notifications
                                                                : notification_sink_t::muted(),
                                          std::move(outcome));
    return {.handled = true,
            .stop = mutated && !finished.accepted,
            .status = std::move(finished.message)};
}

auto dispatch_compose_input_with_travel(const wormedit::ui::compose_input_action_t& input,
                                       compose_input_context_t& context,
                                       wormedit::editor_interaction_result_t& result,
                                       std::string_view& accepted) -> compose_input_family_result_t {
    auto& travel = context.environment.controls.cache.navigation_travel;
    const auto previous_scroll = context.state.viewport_scroll_pixels;
    const auto measure_step = input.kind == WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP;
    auto dispatched = dispatch_compose_input_event(input, context, result, accepted);
    if (is_preview_playing(context.environment.commands))
        travel.cancel();
    else if (measure_step && context.state.viewport_scroll_pixels != previous_scroll)
        travel.begin(context.state, context.environment.document.history.document.revision,
                     previous_scroll);
    return dispatched;
}

void finish_interrupted_compose_travel(const wormedit::ui::compose_input_action_t& input,
                                       compose_input_context_t& context) {
    if (input.kind == WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE) {
        context.environment.controls.cache.navigation_travel.cancel();
        return;
    }
    if (input.kind == WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP ||
        input.kind == WORM_UI_COMPOSE_INPUT_LATCHED_RANGE_SELECTION) return;
    // This input was validated against this revision; its own edit may have advanced history.
    context.environment.controls.cache.navigation_travel.finish(
        context.state, context.ui_action.stamp.document_revision);
}

auto is_lane_key_input(const wormedit::ui::compose_input_action_t& input) -> bool {
    return input.kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS ||
           input.kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_RELEASE;
}

auto is_lane_key_continuation_input(const wormedit::ui::compose_input_action_t& input) -> bool {
    switch (input.kind) {
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP:
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS:
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE:
    case WORM_UI_COMPOSE_INPUT_NAVIGATION_CANCEL:
        return true;
    default:
        return is_lane_key_input(input);
    }
}

auto dispatch_compose_input_step(const wormedit::ui::compose_input_action_t& input,
    compose_input_context_t& context, wormedit::chart_stamp_t& lane_stamp) -> compose_input_step_t {
    wormedit::editor_interaction_result_t result;
    std::string_view accepted = "Compose interaction applied.";
    const auto cursor = capture_cursor_pose(context.state);
    auto dispatched = dispatch_compose_input_with_travel(input, context, result, accepted);
    if (pointer_placement_keeps_cursor(input, result))
        restore_pointer_placement_cursor(context, cursor, result);
    finish_interrupted_compose_travel(input, context);
    // Capture the edit's revision before feedback callbacks can change the document.
    if (is_lane_key_input(input) && result.accepted && result.document_changed) {
        lane_stamp = wormedit::chart_stamp_t::from(context.environment.document.history.document, context.state.chart);
        context.input_chart = context.chart();
    }
    return process_compose_input_result(input, context, std::move(dispatched), result, accepted);
}

auto dispatch_compose_input_batch(compose_input_context_t& context) -> std::string {
    using namespace wormedit;
    auto status = std::string{};
    auto lane_stamp = chart_stamp_t::from(context.environment.document.history.document, context.state.chart);
    for (std::size_t index = 0; index < context.ui_action.input.compose_inputs.size(); ++index) {
        const auto& input = context.ui_action.input.compose_inputs[index];
        // The entry boundary covers item zero; layout/hover setup cannot mutate the document.
        const auto current = is_lane_key_continuation_input(input)
            ? context.is_input_current(lane_stamp) : context.is_input_current();
        if (index != 0 && !current) {
            context.environment.commands.project.compose_gesture.bga_draw_stroke.reset();
            (void)dispatch_editor_action(context.environment.document.history, context.state,
                                         cancel_editor_gesture_action_t{});
            const auto message = stale_action_message("Remaining Compose input");
            notification_sink_t::from(context.notifications)
                .post_feedback(notification_severity_t::warning, notification_source_t::input,
                               message);
            return message;
        }
        auto step = dispatch_compose_input_step(input, context, lane_stamp);
        if (!step.handled) continue;
        status = std::move(step.status);
        if (step.stop) return status;
    }
    if (context.ui_action.compose.marker.note_label_focus_consumed)
        context.environment.controls.cache.frame.focus_note_label_editor = false;
    return status;
}

auto compose_bgm_scroll_content_width(const compose_input_context_t& context) -> double {
    const auto& widths = context.environment.controls.cache.scene.bgm_lane_widths_pixels;
    if (context.environment.controls.cache.stamp().chart != context.state.chart || widths.empty())
        return static_cast<double>(context.bgm_lane_count) * compose_bgm_lane_width_pixels;
    double width{};
    for (const auto value : widths) width += value;
    return width;
}
void apply_compose_viewport_scroll(const wormedit::viewport_scroll_action_t& scroll,
                                   compose_input_context_t& context, std::string& status) {
    using namespace wormedit;
    if (scroll.pane == viewport_pane_t::bgm) {
        if (scroll.delta_x_pixels == 0.0)
            return;
        const auto maximum = std::max(0.0, compose_bgm_scroll_content_width(context) - context.bgm_pane_width);
        auto& retained = context.environment.commands
                             .project.compose_view.bgm_horizontal_scroll_pixels[context.state.chart.value];
        retained = std::clamp(retained + scroll.delta_x_pixels, 0.0, maximum);
        status = "Compose BGM pane scrolled.";
        notification_sink_t::from(context.notifications)
            .post_feedback(notification_severity_t::hint, notification_source_t::input, status);
        return;
    }
    if (scroll.delta_y_pixels == 0.0)
        return;
    // Touchpad motion and latched middle-click autoscroll both drag the needle; wheel notches stay silent.
    if (scroll.continuous || context.environment.controls.viewport.is_autoscroll_active())
        context.environment.commands.project.transport.scrub_scrolled = true;
    if (!context.input_chart) {
        status = "The selected difficulty is no longer available.";
        notification_sink_t::from(context.notifications)
            .post_feedback(notification_severity_t::warning, notification_source_t::input, status);
        return;
    }
    const auto downscroll = compose_field_downscroll(
        *context.input_chart, context.environment.commands.preferences.editor_preferences);
    // Convert displacement to chart direction before routing it to the viewport or playhead.
    const auto chart_delta = compose_wheel_scroll_delta(scroll.delta_y_pixels, downscroll);
    if (is_preview_playing(context.environment.commands)) {
        // Pixel motion (autoscroll, touchpad, inertia) moves the playhead continuously; wheel
        // notches step by beat below.
        if (scroll.continuous || context.environment.controls.viewport.is_autoscroll_active()) {
            const auto outcome = scroll_playing_playhead(context.environment.document.history,
                context.environment.commands, *context.input_chart, context.state, chart_delta);
            status = outcome.message;
            notification_sink_t::from(context.notifications)
                .post_feedback(outcome.severity, outcome.source, status);
            return;
        }
        editor_navigation_action_batch_t batch;
        batch.actions[batch.count++] = chart_delta > 0.0 ? editor_navigation_action_t::cursor_forward
                                                       : editor_navigation_action_t::cursor_backward;
        status = dispatch_compose_navigation_actions(
            batch, context.environment.document.history, context.state,
            &context.environment.commands, context.notifications);
        return;
    }
    const auto result = scroll_compose_navigation_view(
        context.environment.document.history, context.state,
        context.state.viewport_scroll_pixels + chart_delta,
        downscroll ? editor_field_scroll_direction_t::down : editor_field_scroll_direction_t::up);
    status = compose_result_status(result, "Compose field scrolled.");
    const auto severity = result.accepted ? notification_severity_t::hint
                          : !result.diagnostics.empty()
                              ? to_notification_severity(result.diagnostics.front().severity)
                              : notification_severity_t::warning;
    notification_sink_t::from(context.notifications)
        .post_feedback(severity, notification_source_t::input, status);
}

void apply_compose_viewport_actions(const wormedit::viewport_action_batch_t& actions,
                                    compose_input_context_t& context, std::string& status) {
    for (std::size_t index = 0; index < actions.count; ++index) {
        const auto& action = actions[index];
        if (const auto* scroll = std::get_if<wormedit::viewport_scroll_action_t>(&action)) {
            apply_compose_viewport_scroll(*scroll, context, status);
        } else if (const auto* zoom = std::get_if<wormedit::viewport_zoom_action_t>(&action)) {
            const auto result = wormedit::dispatch_editor_action(
                context.environment.document.history, context.state,
                wormedit::adjust_editor_zoom_action_t{
                    .factor = zoom->factor, .anchor_screen_y_pixels = zoom->cursor_y_pixels});
            status = compose_result_status(result, "Compose field zoomed at the pointer.");
            const auto severity =
                result.accepted ? notification_severity_t::hint
                : !result.diagnostics.empty()
                    ? to_notification_severity(result.diagnostics.front().severity)
                    : notification_severity_t::warning;
            notification_sink_t::from(context.notifications)
                .post_feedback(severity, notification_source_t::input, status);
        }
    }
}

void apply_compose_pinch_zoom(const wormedit::ui::compose_viewport_input_t& input,
                              compose_input_context_t& context, std::string& status) {
    if (!std::isfinite(input.zoom_factor) || input.zoom_factor <= 0 ||
        !std::isfinite(input.cursor_y_pixels) || input.cursor_y_pixels < 0 ||
        input.cursor_y_pixels > context.state.viewport_height_pixels) {
        status = "Compose pinch zoom used an invalid scale or anchor.";
        notification_sink_t::from(context.notifications)
            .post_feedback(wormedit::notification_severity_t::warning,
                           wormedit::notification_source_t::input, status);
        return;
    }
    (void)context.environment.controls.viewport.is_normal_edit_press();
    const auto result = wormedit::dispatch_editor_action(
        context.environment.document.history, context.state,
        wormedit::adjust_editor_zoom_action_t{.factor = input.zoom_factor,
                                              .anchor_screen_y_pixels = input.cursor_y_pixels});
    status = compose_result_status(result, "Compose field zoomed at the pinch focus.");
    const auto severity = result.accepted ? wormedit::notification_severity_t::hint
                          : !result.diagnostics.empty()
                              ? to_notification_severity(result.diagnostics.front().severity)
                              : wormedit::notification_severity_t::warning;
    notification_sink_t::from(context.notifications)
        .post_feedback(severity, wormedit::notification_source_t::input, status);
}

auto dispatch_compose_viewport_batch(compose_input_context_t& context,
                                     double viewport_delta_seconds, std::string status)
    -> std::string {
    using namespace wormedit;
    for (std::size_t index = 0; index < context.ui_action.input.compose_viewport_inputs.size(); ++index) {
        // With no object inputs, the entry boundary covers viewport item zero as well.
        if ((index != 0 || context.ui_action.input.compose_inputs.size() != 0) && !context.is_input_current()) {
            const auto message = stale_action_message("Remaining Compose viewport input");
            notification_sink_t::from(context.notifications)
                .post_feedback(notification_severity_t::warning, notification_source_t::input,
                               message);
            return message;
        }
        const auto& input = context.ui_action.input.compose_viewport_inputs[index];
        if (input.kind == WORM_UI_COMPOSE_VIEWPORT_INPUT_PINCH_ZOOM) {
            apply_compose_pinch_zoom(input, context, status);
            continue;
        }
        const auto bgm_pane =
            context.bgm_pane_width > 0.0 && std::isfinite(input.cursor_x_pixels) &&
            input.cursor_x_pixels >= context.bgm_pane_left_pixels &&
            input.cursor_x_pixels <= context.ui_action.input.compose_input_viewport_width_pixels;
        apply_compose_viewport_actions(
            context.environment.controls.viewport.handle_wheel(
                {.pane = bgm_pane ? viewport_pane_t::bgm : viewport_pane_t::chart,
                 .kind = input.kind == WORM_UI_COMPOSE_VIEWPORT_INPUT_COARSE_WHEEL
                             ? viewport_wheel_kind_t::coarse_steps
                             : viewport_wheel_kind_t::smooth_pixels,
                 .delta_x = input.delta_x,
                 .delta_y = !bgm_pane && !input.zoom_modifier &&
                                    context.environment.commands
                                        .preferences.editor_preferences.invert_scroll_wheel
                                ? -input.delta_y
                                : input.delta_y,
                 .zoom_modifier = input.zoom_modifier,
                 .cursor_x_pixels = input.cursor_x_pixels,
                 .cursor_y_pixels = input.cursor_y_pixels}),
            context, status);
    }
    if (std::isfinite(viewport_delta_seconds) && viewport_delta_seconds > 0.0 &&
        context.is_input_current())
        apply_compose_viewport_actions(
            context.environment.controls.viewport.advance(viewport_delta_seconds), context,
            status);
    return status;
}

void reset_compose_autoscroll_if_idle(compose_input_context_t& context) {
    context.environment.controls.cache.frame.viewport_autoscroll_active =
        context.environment.controls.viewport.is_autoscroll_active();
    if (context.environment.controls.cache.frame.viewport_autoscroll_active)
        return;
    context.environment.controls.cache.frame.viewport_autoscroll_anchor_x_pixels = 0.0;
    context.environment.controls.cache.frame.viewport_autoscroll_anchor_y_pixels = 0.0;
    context.environment.controls.cache.frame.viewport_autoscroll_pointer_x_pixels = 0.0;
    context.environment.controls.cache.frame.viewport_autoscroll_pointer_y_pixels = 0.0;
}

} // namespace compose_input_detail

auto consume_minimap_preferences(wormedit::ui::frame_input_t& frame,
                                 application_command_state_t& application) -> bool {
    if (frame.compose_inputs.size() > wormedit::ui::compose_input_admission_limit) return false;
    bool changed = false;
    std::size_t kept = 0;
    for (std::size_t index = 0; index < frame.compose_inputs.size(); ++index) {
        const auto& input = frame.compose_inputs[index];
        if (input.kind == WORM_UI_COMPOSE_INPUT_SET_AUDIO_ANALYSIS_MODE) {
            if (input.audio_analysis_mode >= wormedit::ui::compose_audio_analysis_mode_t::waveform &&
                input.audio_analysis_mode <= wormedit::ui::compose_audio_analysis_mode_t::highs)
                application.project.compose_view.audio_analysis_mode = input.audio_analysis_mode;
        } else if (input.kind == WORM_UI_COMPOSE_INPUT_SET_AUDIO_ONSETS_VISIBLE) {
            application.project.compose_view.audio_onsets_visible = input.overview_primary;
        } else if (input.kind == WORM_UI_COMPOSE_INPUT_SET_MINIMAP_PAUSED_BEHAVIOR) {
            application.preferences.minimap_click_moves_paused_playhead = input.overview_primary;
            changed = true;
        } else if (input.kind == WORM_UI_COMPOSE_INPUT_SET_MINIMAP_NPS) {
            application.project.bgm.bgm_bar_nps_visible = input.overview_primary;
        } else if (input.kind == WORM_UI_COMPOSE_INPUT_BGM_BAR_TOGGLE) {
            application.project.bgm.bgm_bar_hidden = input.overview_primary;
        } else frame.compose_inputs[kept++] = input;
    }
    frame.compose_inputs.resize(kept);
    return changed;
}

auto dispatch_compose_input_action_impl(wormedit::ui::compose_input_window_t& ui_action,
                                        const compose_input_inputs_t& environment,
                                        wormedit::editor_interaction_state_t& state,
                                        double viewport_delta_seconds,
                                        const wormedit::notification_sink_t* notifications)
    -> std::string {
    auto& history = environment.document.history;
    auto& workspace = environment.document.workspace;
    auto& viewport_input = environment.controls.viewport;
    auto& navigation_input = environment.controls.navigation;
    auto& application_state = environment.commands;
    auto& scene_cache = environment.controls.cache;

    using namespace wormedit;
    if (!state.is_pending())
        state.scratch_on_right = application_state.scratch_on_right;
    const chart_stamp_t stamp{
        .document = {.project = history.document.id, .revision = ui_action.stamp.document_revision},
        .chart = ui_action.stamp.chart_id};
    if (workspace.active_tab != workspace_tab_t::compose || !workspace.selected_chart ||
        workspace.selected_chart->value != ui_action.stamp.chart_id.value ||
        !stamp.is_current(history.document, state.chart) ||
        !std::isfinite(ui_action.input.compose_input_viewport_width_pixels) ||
        ui_action.input.compose_input_viewport_width_pixels <= 0.0) {
        scene_cache.navigation_travel.cancel();
        if (workspace.active_tab != workspace_tab_t::compose ||
            (state).is_stale(history.document.revision))
            retire_interrupted_compose_input(history, state, viewport_input, navigation_input,
                                             application_state, scene_cache);
        const auto message = stale_action_message("Compose input");
        notification_sink_t::from(notifications)
            .post_feedback(notification_severity_t::warning, notification_source_t::input, message);
        return message;
    }
    if (ui_action.input.compose_inputs.size() > wormedit::ui::compose_input_admission_limit) {
        scene_cache.navigation_travel.cancel();
        (void)dispatch_editor_action(history, state, cancel_editor_gesture_action_t{});
        const auto message = "Compose input batch exceeded its capacity; the active gesture was canceled.";
        notification_sink_t::from(notifications)
            .post_feedback(notification_severity_t::warning, notification_source_t::input, message);
        return message;
    }
    if (ui_action.input.compose_viewport_inputs.size() > wormedit::ui::compose_viewport_input_admission_limit) {
        scene_cache.navigation_travel.cancel();
        (void)dispatch_editor_action(history, state, cancel_editor_gesture_action_t{});
        const auto message = "Compose viewport input exceeded its capacity; the active gesture was canceled.";
        notification_sink_t::from(notifications)
            .post_feedback(notification_severity_t::warning, notification_source_t::input, message);
        return message;
    }
    const auto* input_chart = history.read_chart(state.chart);
    state.solo_semantic_layer = input_chart
        ? application_state.project.semantic_layer.effective_solo_layer(*input_chart) : std::nullopt;
    if (input_chart != nullptr)
        arm_compose_note_layers(state, application_state, *input_chart);
    const auto bgm_lane_count =
        input_chart == nullptr ? std::size_t{} : input_chart->bgm_source_lanes.size();
    const auto horizontal_layout = compose_horizontal_layout(
        compose_editor_layout_width(
            ui_action.input.compose_input_viewport_width_pixels,
            application_state.project.compose_view.compose_editor_right_pixels),
        input_chart == nullptr ? 0 : maximum_layout_lane_count(*input_chart), bgm_lane_count != 0,
        state.bga_lane_visible && input_chart != nullptr
            ? std::popcount(
                  editor_bga_visible_lane_mask(*input_chart, state.bga_revealed_lane_mask,
                                               state.bga_hidden_lane_mask))
            : 0,
        effective_compose_timing_lane_mask(application_state),
        application_state.project.compose_view.compose_timing_region_width_pixels);
    const auto bgm_pane_width = horizontal_layout.bgm_pane_width_pixels;
    const auto bgm_pane_left_pixels = horizontal_layout.bgm_pane_left_pixels;
    const auto field_left_pixels = horizontal_layout.field_left_pixels;
    const auto field_width_pixels = horizontal_layout.playable_field_width_pixels;
    const auto* chart = history.read_chart(state.chart);
    const auto gesture_active = (state).is_pending();
    auto input_context =
        compose_input_context_t{.environment = environment,
                                .ui_action = ui_action,
                                .state = state,
                                .notifications = notifications,
                                .input_chart = input_chart == nullptr ? nullptr : &*input_chart,
                                .gesture_active = gesture_active,
                                .bgm_lane_count = bgm_lane_count,
                                .bgm_pane_width = bgm_pane_width,
                                .bgm_pane_left_pixels = bgm_pane_left_pixels,
                                .field_left_pixels = field_left_pixels,
                                .field_width_pixels = field_width_pixels};
    update_compose_viewport_pointer_input(ui_action.input, viewport_input, scene_cache, bgm_pane_width,
                                          bgm_pane_left_pixels,
                                          ui_action.input.compose_input_viewport_width_pixels);
    update_compose_pointer_hover(
        ui_action.input, gesture_active, chart == nullptr ? nullptr : &*chart,
        scene_cache.frame.interaction_view ? &*scene_cache.frame.interaction_view : nullptr,
        history.document.revision, field_left_pixels, field_width_pixels, scene_cache,
        application_state.preferences.editor_preferences);
    auto status = dispatch_compose_input_batch(input_context);
    if (ui_action.compose.marker.note_label_focus_consumed) {
        scene_cache.frame.focus_note_label_editor = false;
    }

    status = dispatch_compose_viewport_batch(input_context, viewport_delta_seconds,
                                             std::move(status));
    scene_cache.navigation_travel.advance(state, history.document.revision,
        is_preview_playing(application_state), viewport_delta_seconds);
    reset_compose_autoscroll_if_idle(input_context);
    if (!status.empty()) {
        return status;
    }
    return ui_action.input.compose_inputs.size() != 0 || ui_action.input.compose_viewport_inputs.size() != 0
               ? "Compose input handled."
               : std::string{};
}

// A timing-region drag or reset from the handle on its right edge. 0 keeps the automatic width.
static void apply_compose_timing_region_width(const wormedit::ui::compose_timing_region_request_t& request,
                                       application_command_state_t& application) {
    auto& stored = application.project.compose_view.compose_timing_region_width_pixels;
    if (request.width_reset) stored = 0.0;
    else if (request.width_pixels > 0.0)
        stored = wormedit::ui::compose_timing_region_clamp(
            request.width_pixels, effective_compose_timing_lane_mask(application));
}

void refresh_compose_editor_width(const wormedit::ui::compose_input_window_t& action,
    const wormedit::document_history_t& history, const wormedit::workspace_controller_t& workspace,
    application_command_state_t& application) {
    if (workspace.active_tab == wormedit::workspace_tab_t::compose)
        apply_compose_timing_region_width(action.compose.timing_region, application);
    if (workspace.active_tab != wormedit::workspace_tab_t::compose || !workspace.selected_chart ||
        workspace.selected_chart->value != action.stamp.chart_id.value ||
        history.document.revision != action.stamp.document_revision ||
        !std::isfinite(action.input.compose_input_viewport_width_pixels) || action.input.compose_input_viewport_width_pixels <= 0 ||
        !std::isfinite(action.input.compose_input_editor_right_pixels) || action.input.compose_input_editor_right_pixels <= 0) return;
    application.project.compose_view.compose_editor_right_pixels = compose_editor_layout_width(
        action.input.compose_input_viewport_width_pixels, action.input.compose_input_editor_right_pixels);
}

namespace compose_input_detail {
auto dispatch_bgm_mix_toggle(const wormedit::ui::compose_input_action_t& input,
    const wormedit::ui::compose_input_window_t& action, const wormedit::document_history_t& history,
    const wormedit::workspace_controller_t& workspace, application_command_state_t& application,
    bool& accepted) -> std::string {
    const auto* chart = selected_chart(history, workspace);
    if (!chart || workspace.active_tab != wormedit::workspace_tab_t::compose ||
        action.stamp.chart_id.value != chart->id.value ||
        action.stamp.document_revision != history.document.revision)
        return wormedit::stale_action_message("BGM mix input");
    if (std::ranges::find(chart->bgm_source_lanes, wormedit::object_id_t{input.lane_id.value},
        &wormedit::bgm_source_lane_t::id) == chart->bgm_source_lanes.end())
        return "The BGM lane is no longer available.";
    if (!application.services.transport_set_bgm_mix) return "BGM preview mixing is unavailable.";
    const auto found = application.project.bgm.bgm_lane_mix.find(chart->id.value);
    auto next = found == application.project.bgm.bgm_lane_mix.end() ? bgm_lane_mix_state_t{} : found->second;
    auto& set = input.kind == WORM_UI_COMPOSE_INPUT_BGM_MUTE ? next.muted : next.solo;
    const auto enabled = !set.erase(input.lane_id.value);
    if (enabled) set.insert(input.lane_id.value);
    const auto muted = compose_bgm_muted_lanes(*chart, next);
    if (!application.services.transport_set_bgm_mix(chart->id, muted))
        return "BGM preview mix could not be updated; lane controls were unchanged.";
    application.project.bgm.bgm_lane_mix.insert_or_assign(chart->id.value, std::move(next));
    accepted = true;
    if (input.kind == WORM_UI_COMPOSE_INPUT_BGM_MUTE)
        return enabled ? "BGM lane muted." : "BGM lane unmuted.";
    return enabled ? "BGM lane added to solo mix." : "BGM lane removed from solo mix.";
}
} // namespace compose_input_detail

auto dispatch_compose_bgm_mix_inputs(wormedit::ui::compose_input_window_t& action,
    const wormedit::document_history_t& history, const wormedit::workspace_controller_t& workspace,
    application_command_state_t& application, const wormedit::notification_sink_t* notifications)
    -> std::string {
    if (action.input.compose_inputs.size() > wormedit::ui::compose_input_admission_limit) return {};
    std::size_t kept{};
    std::string status;
    for (std::size_t index = 0; index < action.input.compose_inputs.size(); ++index) {
        const auto& input = action.input.compose_inputs[index];
        if (input.kind != WORM_UI_COMPOSE_INPUT_BGM_MUTE && input.kind != WORM_UI_COMPOSE_INPUT_BGM_SOLO) {
            action.input.compose_inputs[kept++] = input;
            continue;
        }
        bool accepted{};
        status = dispatch_bgm_mix_toggle(input, action, history, workspace, application, accepted);
        notification_sink_t::from(notifications)
            .post_feedback(accepted ? wormedit::notification_severity_t::hint
                                    : wormedit::notification_severity_t::warning,
                           wormedit::notification_source_t::audio, status);
    }
    action.input.compose_inputs.resize(kept);
    return status;
}

auto dispatch_compose_input_action(wormedit::ui::compose_input_window_t& ui_action,
                                   const compose_input_inputs_t& environment,
                                   wormedit::editor_interaction_state_t& state,
                                   double viewport_delta_seconds, bool post_notifications)
    -> std::string {
    auto& history = environment.document.history;
    auto& workspace = environment.document.workspace;
    auto& application_state = environment.commands;
    auto& scene_cache = environment.controls.cache;
    const auto* notifications = post_notifications ? &environment.document.notifications : nullptr;

    const auto mix_status = dispatch_compose_bgm_mix_inputs(ui_action, history, workspace,
        application_state, notifications);
    if (!mix_status.empty() && ui_action.input.compose_inputs.size() == 0) {
        refresh_compose_editor_width(ui_action, history, workspace, application_state);
        return mix_status;
    }
    // View-only BGM bar inputs never reach the editor dispatcher.
    const bgm_bar_input_context_t bgm_bar_context{
        .total_frames = scene_cache.waveform.waveform_overview_total_frames,
        .visible_begin_fraction = ui_action.input.minimap.visible_begin_fraction,
        .visible_end_fraction = ui_action.input.minimap.visible_end_fraction,
        .project = history.document.id,
        .chart = state.chart,
        .document_revision = history.document.revision,
        .asset = workspace.transport.audio_asset.value_or(asset_id_t{})};
    (void)consume_bgm_bar_inputs(ui_action.input, application_state.project.bgm.bgm_bar_range,
                                 application_state.project.bgm.bgm_bar_pan_override, bgm_bar_context);
    const bool preference_changed = consume_minimap_preferences(ui_action.input, application_state);
    if (preference_changed && ui_action.input.compose_inputs.size() == 0) {
        const auto message = "Minimap paused-click preference changed for this session.";
        notification_sink_t::from(notifications)
            .post_feedback(wormedit::notification_severity_t::hint,
                           wormedit::notification_source_t::input, message);
        return message;
    }
    const auto status = dispatch_compose_input_action_impl(ui_action, environment, state,
                                                           viewport_delta_seconds, notifications);
    refresh_compose_editor_width(ui_action, history, workspace, application_state);
    (void)compose_minimap_start_frame(application_state, history, &state);
    return status;
}

auto selected_chart(const wormedit::document_history_t& history,
                    const wormedit::workspace_controller_t& workspace)
    -> const wormedit::chart_document_t* {
    if (!workspace.selected_chart) {
        return nullptr;
    }
    return history.read_chart(*workspace.selected_chart);
}

auto visible_semantic_layer_by_id(const wormedit::chart_document_t& chart, wormedit::layer_id_t id)
    -> const wormedit::semantic_layer_t* {
    const auto found =
        std::ranges::find(chart.semantic_layers, id, &wormedit::semantic_layer_t::id);
    return found != chart.semantic_layers.end() && found->visible ? &*found : nullptr;
}

} // namespace wormedit::sys
