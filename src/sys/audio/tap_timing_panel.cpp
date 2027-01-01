#include "sys/audio/tap_timing_panel.h"
#include "sys/audio/tap_clock.h"
#include "sys/audio/tap_timing_runtime.h"
#include "sys/commands/application_commands.h"
#include "ui/frontend/timing_edit.h"
#include "ui/frontend/timing_preview.h"

#include <wormedit/core/command_registry.h>
#include <wormedit/core/notifications.h>

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/audio/preview_session.h>
#endif

#include <algorithm>

namespace wormedit::sys {
namespace {

auto tap_music_available(const song_document_t& document, bool source_available, asset_id_t selected_music)
    -> bool {
    if (source_available || selected_music) return true;
    return std::ranges::any_of(document.resources, [&](const resource_entry_t& resource) {
        return std::ranges::find(resource.roles, resource_role_t::music) != resource.roles.end() &&
            document.find_audio_asset(resource.asset) != nullptr;
    });
}

void post_tap_apply_feedback(const document_command_result_t& result, const notification_sink_t& notifications) {
    if (result)
        notifications.post(notification_severity_t::success, notification_source_t::edit,
                           "Applied initial BPM and audio offset.");
    else
        notifications.post_rejection(notification_source_t::edit, result.diagnostics, "Tap timing Apply rejected.");
}

} // namespace

auto dispatch_tap_panel_action(tap_timing_runtime_t& runtime, const ui::tap_timing_action_t& action,
                               document_history_t& history, tap_clock_t& tap_clock, bool timing_locked,
                               notification_sink_t& notifications) -> std::optional<document_command_result_t> {
    const auto clock = tap_clock.read();
    if (action.toggle) runtime.toggle();
    if (action.close) runtime.set_visible(false);
    if (action.reset) runtime.reset();
    if (action.choose_bpm && action.bpm_choice <= 2)
        runtime.set_bpm_choice(static_cast<tap_bpm_choice_t>(action.bpm_choice));
    if (action.apply && !action.choose_bpm) {
        auto result = runtime.apply(history, clock, action.apply_revision, timing_locked);
        post_tap_apply_feedback(result, notifications);
        return result;
    }
    return std::nullopt;
}

void build_tap_timing_view(tap_timing_runtime_t& runtime, const song_document_t& document, tap_clock_t& tap_clock,
                           command_registry_t& registry, ui::tap_timing_view_t& target, asset_id_t selected_music) {
    const auto clock = runtime.visible() ? tap_clock.read() : tap_timing_clock_t{};
    if (runtime.visible()) (void)runtime.observe(clock);
    const auto state = runtime.state();
    (void)update_command_state(registry, {"timing.tap_assistant"}, true, state.visible);
    (void)update_command_state(registry, {"timing.tap"}, state.visible, std::nullopt);
    target.visible = state.visible;
    target.playing = state.playing;
    target.source_available = state.source_available;
    target.beats_per_measure = state.beats_per_measure;
    target.active_segment = state.active_segment;
    target.downbeat_flash = state.downbeat_flash;
    target.tap_flash = state.tap_flash;
    target.tap_segment = state.tap_segment;
    target.timing_locked = state.timing_locked;
    target.music_available = state.visible && tap_music_available(document, state.source_available, selected_music);
    target.tap_count = state.tap_count;
    target.tap_capacity = state.tap_capacity;
    target.status = state.status;
    target.bpm_choice = static_cast<std::uint8_t>(runtime.bpm_choice());
    const auto& proposal = runtime.apply_proposal();
    target.apply_available = proposal.has_value();
    if (proposal) {
        target.apply_revision = proposal->stamp.document.revision;
        target.proposed_bpm = to_double(proposal->payload.beats_per_minute);
        target.proposed_offset_ms = 1000.0 * proposal->payload.beat_zero_audio_offset_seconds.numerator /
                                   proposal->payload.beat_zero_audio_offset_seconds.denominator;
    }
    if (!state.estimate) return;
    target.estimate_available = true;
    target.stable = state.estimate->stable;
    target.bpm = state.estimate->bpm;
    target.ms_per_beat = 60'000 / target.bpm;
    target.offset_ms = state.estimate->phase_frame * 1000 / clock.sample_rate;
    target.deviation_ms = state.estimate->residual_standard_deviation_ms;
    target.confidence = state.estimate->confidence;
}

auto prepare_tap_proposal(tap_timing_runtime_t& runtime, tap_clock_t& tap_clock,
                          const song_document_t& document, bool timing_locked)
    -> const std::optional<proposal_t<tap_timing_apply_proposal_t>>& {
    if (runtime.visible()) (void)runtime.observe(tap_clock.read());
    runtime.prepare_apply(document, timing_locked);
    return runtime.apply_proposal();
}

auto invoke_tap_command(application_command_kind_t command, tap_timing_runtime_t& tap, tap_clock_t& tap_clock,
                        std::optional<std::uint64_t> event_ns, notification_sink_t& notifications) -> bool {
    if (command == application_command_kind_t::timing_tap_assistant) {
        tap.toggle();
        (void)tap.observe(tap_clock.read());
        return true;
    }
    if (command != application_command_kind_t::timing_tap) return false;
    const auto clock = tap_clock.read();
    const auto result = tap.tap(event_ns.value_or(clock.observed_ns), clock);
    const auto state = tap.state();
    if (!state.status.empty()) {
        const bool guidance = result == tap_timing_result_t::ignored || result == tap_timing_result_t::not_playing;
        notifications.post_feedback(guidance ? notification_severity_t::hint : notification_severity_t::warning,
                                    notification_source_t::input, state.status);
    }
    return true;
}

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
void publish_tap_assist_grid(const tap_timing_runtime_t& runtime, audio::preview_session_t& session,
                             std::optional<tap_timing_assist_publication_t>& published) {
    const auto publication = runtime.assist_publication();
    if (published == publication) return;
    if (session.set_assist_grid(publication.active, publication.grid)) published = publication;
}
#endif

} // namespace wormedit::sys
