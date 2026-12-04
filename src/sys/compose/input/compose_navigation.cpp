#include "sys/compose/input/compose_navigation.h"
#include "sys/compose/input/compose_playhead_skip.h"
#include <wormedit/core/virtual_canvas.h>
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_dispatch.h>
#include <algorithm>
#include <variant>

namespace wormedit::sys {
namespace {
auto navigation_frame(const chart_document_t& chart,
                       const application_command_state_t& application,
                       const compose_navigation_target_t& target,
                       const measure_index_t* measures) -> std::optional<std::uint64_t> {
    auto frame = target.preview_frame;
    if (!frame) {
        if (target.canvas_measure || !measures) return std::nullopt;
        const auto timing = timing_index_t::from(chart, {.allow_bounded_clock = true});
        if (!timing.value) return std::nullopt;
        frame = bookmark_preview_frame(*timing.value, *measures, target.position, std::nullopt);
    }
    if (!frame) return std::nullopt;
    if (application.services.transport_preview_frame_from_source)
        frame = application.services.transport_preview_frame_from_source(*frame);
    const auto end = application.services.transport_preview_end_frame
        ? application.services.transport_preview_end_frame() : std::nullopt;
    return end ? std::optional{std::min(*frame, *end)} : frame;
}
}

auto compose_navigation_transport_policy(const application_command_state_t& application,
    bool minimap, bool primary) -> compose_navigation_transport_t {
    if (is_preview_playing(application)) return compose_navigation_transport_t::seek;
    const bool paused = application.services.transport_preview_paused && application.services.transport_preview_paused();
    if (!minimap || !paused) return compose_navigation_transport_t::keep;
    return primary != application.preferences.minimap_click_moves_paused_playhead
        ? compose_navigation_transport_t::seek : compose_navigation_transport_t::stop;
}

auto apply_compose_navigation_transport(application_command_state_t& application,
                                        compose_navigation_transport_t policy,
                                        std::optional<std::uint64_t> frame,
                                        std::optional<std::int64_t> audio_milliseconds,
                                        bool keep_seek_rejection)
    -> compose_action_outcome_t {
    if (policy != compose_navigation_transport_t::seek) {
        if (policy == compose_navigation_transport_t::stop && application.services.transport_stop)
            application.services.transport_stop();
        return compose_action_outcome_t::from({}, notification_severity_t::hint,
                                              notification_source_t::input);
    }
    if (audio_milliseconds) {
        if (!application.services.transport_seek_audio_milliseconds)
            return compose_action_outcome_t::blocked("Audio-time bookmark seek is unavailable.",
                                                     notification_source_t::input);
        application.invalidate_playing_seek_records();
        auto outcome = application.services.transport_seek_audio_milliseconds(*audio_milliseconds);
        // Navigation has always accepted an available seek service, including opaque failures.
        outcome.accepted = outcome.accepted || !keep_seek_rejection;
        return outcome;
    }
    if (!frame || !application.services.transport_seek)
        return compose_action_outcome_t::blocked("Chart preview seek is unavailable.",
                                                 notification_source_t::input);
    application.invalidate_playing_seek_records();
    auto outcome = application.services.transport_seek(*frame);
    outcome.accepted = outcome.accepted || !keep_seek_rejection;
    return outcome;
}

auto move_compose_navigation_cursor(document_history_t& history, editor_interaction_state_t& state,
    const compose_navigation_target_t& target, std::uint64_t expected_revision) -> editor_interaction_result_t {
    auto candidate = state;
    set_cursor_screen_anchor(candidate,
        editor_cursor_screen_anchor(candidate.viewport_height_pixels, candidate.scroll_direction),
        candidate.scroll_direction);
    if (!target.canvas_measure) {
        auto result = dispatch_editor_action(history, candidate,
            jump_edit_cursor_action_t{target.position, expected_revision});
        if (result.accepted) state = std::move(candidate);
        return result;
    }
    if (expected_revision != history.document.revision) return {};
    auto result = dispatch_editor_action(history, candidate,
        select_bms_canvas_measure_action_t{*target.canvas_measure});
    if (result.accepted) {
        // Canvas-measure picking also selects objects; navigation retains the selection.
        restore_cursor_pose(state, capture_cursor_pose(candidate));
        state.active_lane = candidate.active_lane;
    }
    return result;
}

auto scroll_compose_navigation_view(document_history_t& history, editor_interaction_state_t& state,
    double target_scroll, std::optional<editor_field_scroll_direction_t> direction) -> editor_interaction_result_t {
    const auto scroll_direction = direction.value_or(state.scroll_direction);
    return dispatch_editor_action(history, state, scroll_editor_view_action_t{
        target_scroll - state.viewport_scroll_pixels,
        editor_cursor_screen_anchor(state.viewport_height_pixels, scroll_direction), scroll_direction});
}

auto reset_compose_navigation_view(document_history_t& history, editor_interaction_state_t& state)
    -> editor_interaction_result_t {
    auto candidate = state;
    auto result = dispatch_editor_action(history, candidate, adjust_editor_zoom_action_t{
        .factor = default_pixels_per_standard_measure / candidate.pixels_per_standard_measure,
        .anchor_screen_y_pixels = std::nullopt});
    if (result.accepted) result = scroll_compose_navigation_view(history, candidate, 0);
    if (result.accepted) state = std::move(candidate);
    return result;
}

auto seek_compose_navigation_position(const document_history_t& history,
                                      const chart_document_t& chart,
                                      application_command_state_t& application,
                                      const compose_navigation_target_t& target,
                                      const measure_index_t* measures)
    -> compose_action_outcome_t {
    if (!measures && !target.audio_milliseconds && !target.preview_frame && !target.canvas_measure) {
        const auto* indices = history.indices(chart.id);
        measures = indices && indices->measures ? &*indices->measures : nullptr;
    }
    const auto frame = target.audio_milliseconds ? std::nullopt : navigation_frame(chart, application, target, measures);
    return apply_compose_navigation_transport(application, compose_navigation_transport_t::seek,
                                               frame, target.audio_milliseconds,
                                               target.keep_seek_rejection);
}

auto navigate_compose_position(document_history_t& history, editor_interaction_state_t& state,
                               application_command_state_t& application,
                               const compose_navigation_target_t& target,
                               std::uint64_t expected_revision) -> compose_action_outcome_t {
    if (!document_stamp_t{.project = history.document.id, .revision = expected_revision}
             .is_current(history.document))
        return compose_action_outcome_t::from(stale_action_message("Compose navigation"),
                                              notification_severity_t::warning,
                                              notification_source_t::input, false, false);
    if ((state).is_pending())
        return compose_action_outcome_t::from(
            "Finish or cancel the active Compose gesture before navigating.",
            notification_severity_t::warning, notification_source_t::input, false, false);
    const auto* chart = history.read_chart(state.chart);
    if (!chart)
        return compose_action_outcome_t::from("The selected difficulty is no longer available.",
                                              notification_severity_t::warning,
                                              notification_source_t::input, false, false);
    const auto playing = is_preview_playing(application);
    const auto policy = compose_navigation_transport_policy(application, target.minimap, target.primary);
    auto candidate = state;
    if (!playing || target.minimap) {
        auto moved = move_compose_navigation_cursor(history, candidate, target, expected_revision);
        if (!moved.accepted)
            return compose_action_outcome_t::from(
                std::move(moved), "The requested chart position could not be reached.",
                notification_source_t::input, compose_interaction_message_policy_t::supplied);
    }
    auto outcome = policy == compose_navigation_transport_t::seek
        ? seek_compose_navigation_position(history, *chart, application, target)
        : apply_compose_navigation_transport(application, policy, std::nullopt);
    if (outcome.accepted && outcome.message.empty())
        outcome.message = playing ? "Compose playhead moved." : "Compose cursor moved.";
    if (outcome.accepted && (!playing || target.minimap)) state = std::move(candidate);
    return outcome;
}

auto navigate_compose_measure(document_history_t& history, editor_interaction_state_t& state,
                              application_command_state_t& application, std::uint64_t number)
    -> compose_action_outcome_t {
    const auto* chart = history.read_chart(state.chart);
    if (!chart)
        return compose_action_outcome_t::from("The selected difficulty is no longer available.",
                                              notification_severity_t::warning,
                                              notification_source_t::input, false, false);
    compose_navigation_target_t target;
    if (has_chart_virtual_tail(*chart)) {
        const auto bms = chart->source_family == format_family_t::bms;
        if (!bms && number == 0)
            return compose_action_outcome_t::from("The requested measure is outside this chart.",
                                                  notification_severity_t::warning,
                                                  notification_source_t::input, false, false);
        const auto index = bms ? number : number - 1;
        if (index >= virtual_tail_measure_limit(*chart))
            return compose_action_outcome_t::from("The requested measure is outside this chart.",
                                                  notification_severity_t::warning,
                                                  notification_source_t::input, false, false);
        target.canvas_measure = static_cast<std::size_t>(index);
        if (index < chart->measures.size()) {
            target.position = {chart->measures[static_cast<std::size_t>(index)].id, 0};
            target.canvas_measure.reset();
        }
    } else {
        if (number == 0 || number > chart->measures.size())
            return compose_action_outcome_t::from("The requested measure is outside this chart.",
                                                  notification_severity_t::warning,
                                                  notification_source_t::input, false, false);
        target.position = {chart->measures[static_cast<std::size_t>(number - 1)].id, 0};
    }
    auto outcome = navigate_compose_position(history, state, application, target, history.document.revision);
    if (outcome.accepted && !is_preview_playing(application))
        outcome.message = "Compose cursor moved to the requested measure.";
    return outcome;
}

} // namespace wormedit::sys
