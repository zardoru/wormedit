#include "sys/app/application_transport.h"

#include "sys/app/application_command_state.h"
#include "sys/app/semantic_layer_state.h"
#include "sys/app/application_editor_views.h"
#include "sys/app/frame_demand.h"
#include "sys/app/frame_timing.h"
#include "sys/app/project_session.h"
#include "sys/app/thread_priority.h"
#include "sys/app/touchpad_fingers.h"
#include "sys/app/transport_commands.h"
#include "sys/audio/audio_options_runtime.h"
#include "sys/audio/audio_source_registration.h"
#include "sys/audio/audio_transport_frame.h"
#include "sys/audio/chart_preview_state.h"
#include "sys/audio/preview_cursor_frame.h"
#include "sys/audio/project_audio_sources.h"
#include "sys/audio/scrub_controller.h"
#include "sys/audio/scrub_position.h"
#include "sys/audio/waveform_analysis_runtime.h"
#include "sys/compose/input/compose_input.h"
#include "sys/compose/input/compose_minimap_navigation.h"
#include "sys/compose/input/compose_playhead_skip.h"
#include "sys/preferences/options_runtime.h"

#include <wormedit/audio/object_audition.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_keyboard.h>

#include <chrono>
#include <filesystem>
#include <utility>

namespace wormedit::sys {
namespace {

auto routine_transport_severity(wormedit::notification_severity_t severity, bool accepted)
    -> wormedit::notification_severity_t {
    if (!accepted || severity == wormedit::notification_severity_t::warning ||
        severity == wormedit::notification_severity_t::error) return severity;
    return wormedit::notification_severity_t::hint;
}

auto loop_region_for_selection(const wormedit::document_history_t& history,
                               const wormedit::chart_document_t& chart,
                               wormedit::position_span_t selection,
                               std::uint64_t requested_begin_row,
                               std::uint64_t requested_end_row)
    -> std::optional<wormedit::audio::preview_loop_region_t> {
    using namespace wormedit;
    const auto* indices = history.indices(chart.id);
    const auto* measures = indices && indices->measures ? &*indices->measures : nullptr;
    if (!measures) return std::nullopt;
    const auto begin_row = (*measures).row_of(selection.begin);
    const auto end_row = (*measures).row_of(selection.end);
    if (!begin_row || !end_row || *begin_row != requested_begin_row ||
        *end_row != requested_end_row || *begin_row >= *end_row) return std::nullopt;
    const auto built_timing = timing_index_t::from(chart, {.allow_bounded_clock = true});
    if (!built_timing.value) return std::nullopt;
    const auto begin = sys::preview_cursor_frame(chart, *built_timing.value, selection.begin, 0.0, &indices->measures);
    const auto end = sys::preview_cursor_frame(chart, *built_timing.value, selection.end, 0.0, &indices->measures);
    const auto* begin_frame = std::get_if<std::uint64_t>(&begin);
    const auto* end_frame = std::get_if<std::uint64_t>(&end);
    if (!begin_frame || !end_frame || *begin_frame >= *end_frame) return std::nullopt;
    return audio::preview_loop_region_t{*begin_frame, *end_frame};
}

void post_audio_inventory_feedback(std::optional<std::size_t> unavailable,
    const wormedit::notification_sink_t& notifications) {
    if (unavailable && *unavailable != 0)
        notifications.post(wormedit::notification_severity_t::warning,
            wormedit::notification_source_t::audio,
            std::to_string(*unavailable) + " audio asset(s) are unavailable for preview.");
}

} // namespace

struct application_transport_t::implementation_t final : transport_commands_t {
    implementation_t(project_session_t& session, application_command_state_t& commands,
                     editor_views_t& views, notification_sink_t& notifications)
        : session(session), commands(commands), views(views), notifications(notifications) {}

    project_session_t& session;
    application_command_state_t& commands;
    editor_views_t& views;
    notification_sink_t& notifications;

    audio_options_runtime_t options{};
    metronome_t metronome{};
    project_audio_sources_t project_sources{.metronome = &metronome};
    audio::decoded_block_cache_t audition_cache{};
    audio::transport_t audition_transport{audition_cache};
    audio::audition_transport_bridge_t audition_bridge{audition_transport};
    audio::object_audition_controller_t object_audition{audition_bridge};
    audio::audition_session_t audition_session{project_sources.registry(), audition_transport,
                                               audition_bridge};
    sdl_audition_output_t audition_output{audition_session};
    audio::decoded_block_cache_t preview_cache{audio::preview_block_cache_limits()};
    runtime::waveform_analysis_t waveform_runtime{project_sources.registry(), &preview_cache,
                                                  notifications};
    audio::transport_t preview_transport{preview_cache};
    audio::preview_transport_bridge_t preview_bridge{preview_transport};
    audio::preview_session_t preview_session{project_sources.registry(), preview_transport,
                                             preview_bridge};
    audio::resident_sample_store_t resident_samples{};
    sdl_preview_output_t preview_output{preview_session};
    sdl_scrub_output_t scrub_output{project_sources.registry()};
    scrub_controller_t scrub{scrub_output, preview_output};
    std::vector<audio::scrub_segment_t> scrub_segments{};
    std::optional<runtime::chart_preview_t::source_key_t> scrub_segments_key{};
    runtime::chart_preview_t preview_state{};
    task_scheduler_t audition_probe_scheduler{2, 4, background_scheduler_options()};
    resident_sample_loader_t resident_loader{resident_samples, audition_probe_scheduler};

    void sync_layer_assist_selection() {
        if (commands.project.semantic_layer->layer_assist_chart ==
            session.workspace.selected_chart) {
            (void)preview_state.set_layer_assist(
                session.workspace.selected_chart.value_or(wormedit::chart_id_t{}),
                commands.project.semantic_layer->layer_assist_layers, preview_session);
        } else {
            (void)preview_state.set_layer_assist(
                session.workspace.selected_chart.value_or(wormedit::chart_id_t{}), {},
                preview_session);
        }
    }

    void sync_bgm_mix_selection() {
        const auto* chart = wormedit::sys::selected_chart(session.history, session.workspace);
        const auto found = chart ? commands.project.bgm.bgm_lane_mix.find(chart->id.value)
                                 : commands.project.bgm.bgm_lane_mix.end();
        const auto muted = chart && found != commands.project.bgm.bgm_lane_mix.end()
                               ? wormedit::sys::compose_bgm_muted_lanes(*chart, found->second)
                               : std::vector<std::uint64_t>{};
        preview_state.set_bgm_mix(chart ? chart->id : wormedit::chart_id_t{}, muted,
                                                preview_session);
    }

    auto sync_hitsound_monitoring(bool enabled) -> std::string {
        auto& preview = preview_session;
        if (preview.is_hitsounds_enabled() == enabled) return {};
        preview.set_hitsounds_enabled(enabled);
        if (!preview_output.playing()) return {};
        const auto refreshed = preview_output.seek(preview_output.timeline_frame());
        if (refreshed) return {};
        return refreshed.message().empty() ? "Could not refresh hitsound playback monitoring."
                                           : std::string{refreshed.message()};
    }

    auto set_loop_selection(wormedit::chart_id_t chart_id, std::uint64_t expected_revision,
                              std::uint64_t begin_row, std::uint64_t end_row, bool enabled)
        -> bool override {
        if (!session.workspace.selected_chart || *session.workspace.selected_chart != chart_id ||
            session.history.document.revision != expected_revision)
            return false;
        if (!enabled)
            return preview_output.set_loop_region(std::nullopt);
        const auto* chart = selected_chart(session.history, session.workspace);
        if (session.workspace.active_tab != wormedit::workspace_tab_t::compose || !chart ||
            chart->id != chart_id || !views.project.compose_interaction_state ||
            views.project.compose_interaction_state->chart != chart_id ||
            !views.project.compose_interaction_state->retained_selection_range)
            return false;
        if (preview_state.compile_if_needed(*chart, session.history.document, project_sources))
            return false;
        auto region = loop_region_for_selection(
            session.history, *chart, *views.project.compose_interaction_state->retained_selection_range, begin_row, end_row);
        if (region) {
            region->begin_frame = preview_state.collapsed_frame(region->begin_frame);
            region->end_frame = preview_state.collapsed_frame(region->end_frame);
            if (region->begin_frame >= region->end_frame) return false;
        }
        if (!region || (preview_output.playing() &&
                        !preview_state.matches_selection(session.history.document,
                                                                       session.workspace)))
            return false;
        if (!preview_output.set_loop_region(region))
            return false;
        if (preview_output.playing()) {
            const auto sought = preview_output.seek(region->begin_frame);
            if (!sought) {
                static_cast<void>(preview_output.set_loop_region(std::nullopt));
                return false;
            }
            preview_state.resume_frame = region->begin_frame;
            preview_state.paused = false;
        } else {
            const auto previous_frame = preview_state.resume_frame;
            const auto was_paused = preview_state.paused;
            preview_state.resume_frame = region->begin_frame;
            preview_state.paused = false;
            static_cast<void>(preview_state.play_pause(
                chart, session.history.document, project_sources,
                audition_output,
                preview_session, preview_output, std::nullopt, false,
                preview_state.source_frame(region->begin_frame)));
            if (!preview_output.playing()) {
                preview_state.resume_frame = previous_frame;
                preview_state.paused = was_paused;
                static_cast<void>(preview_output.set_loop_region(std::nullopt));
                return false;
            }
        }
        views.inline_preview_cursor.capture(
            views.project.compose_interaction_state ? &*views.project.compose_interaction_state : nullptr);
        views.inline_preview_cursor.capture_follow_anchor(
            session.history,
            views.project.compose_interaction_state ? &*views.project.compose_interaction_state : nullptr);
        return true;
    }

    void refresh_options_request(const ui::options_action_t& action, options_runtime_t& runtime) {
        if (action.kind == WORM_UI_OPTIONS_REFRESH_AUDIO_DEVICES && runtime.visible &&
            action.revision == runtime.revision && runtime.category == WORM_UI_OPTIONS_AUDIO)
            options.refresh_devices(runtime);
    }

    void service_audio_options(const audio_preferences_t& audio, options_runtime_t& runtime) {
        const auto message = options.service(
            audio, runtime,
            audition_output, preview_output, metronome,
            preview_state, audition_session.is_active(),
            &scrub_output);
        if (!message.empty())
            notifications.post(notification_severity_t::warning, notification_source_t::audio, message);
    }

    // Where continuous scrolling has dragged the playing playhead, as a playback timeline frame.
    auto scrub_timeline_frame(const wormedit::chart_document_t& chart)
        -> std::optional<std::uint64_t> {
        auto& state = preview_state;
        const auto& compiled = state.compiled.value();
        if (!compiled.timing) return std::nullopt;
        std::optional<std::uint64_t> source;
        // A held scroll is the needle even on the frame its muted preview runs out.
        const auto& scrolled = commands.project.transport.last_playhead_scroll;
        const auto row = scrolled && scrolled->chart == chart.id ? std::optional{scrolled->row}
            : preview_output.playing()
            ? commands.project.transport.preview_playhead_absolute_row : std::nullopt;
        if (row) source = wormedit::sys::scrub_source_frame_at_row(*compiled.timing, *row);
        return source ? std::optional{state.collapsed_frame(*source)} : std::nullopt;
    }

    // Scrub audio: smooth scrolling plays the song like a needle on a record.
    void service_scrub_audio(bool scrub_enabled) {
        auto& state = preview_state;
        const bool scrolled = std::exchange(commands.project.transport.scrub_scrolled, false);
        // The needle is only down while the chart plays (the controller decides, see
        // scrub_frame_input_t), and Tab-modified scrolling (the fast wheel) is navigation.
        const bool playing = preview_output.playing();
        const bool tab_held = SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_TAB];
        const bool enabled = scrub_enabled && playing;
        const auto* chart = selected_chart(session.history, session.workspace);
        const auto* cursor = current_compose_cursor();
        // The first scroll of a chart prepares what playback would: the song's place on the timeline.
        if (scrolled && enabled && chart && cursor &&
            !state.matches_selection(session.history.document, session.workspace))
            static_cast<void>(state.compile_if_needed(*chart, session.history.document,
                                                      project_sources));
        const bool ready = chart && cursor && state.compiled.has_value() &&
                           state.matches_selection(session.history.document, session.workspace);
        if (ready && scrub_segments_key != state.compiled.key()) {
            scrub_segments = wormedit::sys::scrub_segments_of(state.compiled.value());
            scrub_segments_key = state.compiled.key();
        }
        const auto& fingers = wormedit::sys::touchpad_fingers();
        scrub.update({
            .now_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),
            .enabled = scrub_enabled && ready,
            .scrolled = scrolled && !tab_held,
            .playing = playing,
            .playhead_held = commands.project.transport.last_playhead_scroll.has_value(),
            .preview_ran_out = preview_output.ran_to_end(),
            .timeline_frame = ready ? scrub_timeline_frame(*chart) : std::nullopt,
            .fingers = fingers.is_reported() ? std::optional{fingers.count()} : std::nullopt,
            .segments = scrub_segments,
        });
    }

    // After scrub audio has decided whether it still holds playback for this frame. The song
    // stays muted while the hold lasts; the release seek unmutes it while the device is paused.
    void hold_scrolled_playhead() {
        const auto* chart = session.workspace.active_tab == workspace_tab_t::compose
            ? selected_chart(session.history, session.workspace) : nullptr;
        const auto outcome = wormedit::sys::hold_scrolled_playhead(session.history, commands, chart,
            {.scrub_holding = scrub.holds_playback(), .preview_ran_out = preview_output.ran_to_end()});
        if (outcome && !outcome->accepted)
            notifications.post(outcome->severity, outcome->source, outcome->message);
    }

    auto current_compose_cursor() -> editor_interaction_state_t* {
        auto& cursor = views.project.compose_interaction_state;
        if (session.workspace.active_tab != workspace_tab_t::compose || !cursor ||
            cursor->chart != session.workspace.selected_chart)
            return nullptr;
        return &*cursor;
    }

    auto publish_preview_feedback(std::string message) -> std::string {
        notifications.post_feedback(
            routine_transport_severity(preview_state.feedback.severity, preview_state.feedback.accepted),
            notification_source_t::audio, message);
        return message;
    }

    auto play_pause() -> std::string override {
        commands.invalidate_playing_seek_records();
        const auto* compose_cursor = current_compose_cursor();
        const bool starting = !is_inline_active();
        if (starting && compose_cursor && compose_cursor->virtual_bms_cursor_row) {
            constexpr auto message = "Materialize the cursor measure before starting chart preview.";
            notifications.post_feedback(notification_severity_t::warning, notification_source_t::audio, message);
            return message;
        }
        const auto exact_start = starting ? wormedit::sys::compose_minimap_start_frame(
                                                commands, session.history, compose_cursor)
                                          : std::nullopt;
        const auto* indices = starting && !exact_start && compose_cursor
            ? session.history.indices(compose_cursor->chart) : nullptr;
        const auto* geometry = indices ? &indices->measures : nullptr;
        auto result = preview_state.play_pause(
            selected_chart(session.history, session.workspace), session.history.document,
            project_sources, audition_output, preview_session,
            preview_output,
            compose_cursor ? std::optional{compose_cursor->cursor} : std::nullopt, false,
            exact_start, compose_cursor ? compose_cursor->cursor_subrow : 0.0, geometry);
        if (starting && preview_output.playing()) {
            commands.project.transport.minimap_start_frame.reset();
            views.inline_preview_cursor.capture(compose_cursor);
        }
        if (preview_output.playing())
            views.inline_preview_cursor.capture_follow_anchor(session.history, compose_cursor);
        return publish_preview_feedback(std::move(result));
    }

    // Every seek ends a repeat sequence and a held scroll; callers that keep a record write it
    // after their seek returns.
    auto seek(std::uint64_t frame) -> compose_action_outcome_t override {
        commands.invalidate_playing_seek_records();
        if (auto* cursor = current_compose_cursor(); !is_inline_active() && cursor) {
            if (cursor->is_pending())
                return compose_action_outcome_t::blocked(
                    "Finish or cancel the active Compose gesture before seeking.",
                    wormedit::notification_source_t::input);
            return seek_stopped_compose_transport(session.history, *cursor,
                views.project.compose_scene_cache, preview_state.source_frame(frame));
        }
        const auto result = preview_state.seek(
            frame, session.history.document, session.workspace, audition_output,
            preview_session, preview_output);
        return compose_action_outcome_t::from(result, preview_state.feedback.severity,
                                              wormedit::notification_source_t::audio, false,
                                              preview_state.feedback.accepted);
    }

    auto audio_milliseconds() const -> std::optional<std::int64_t> override {
        return preview_state.audio_milliseconds(
            session.history.document, session.workspace, preview_session);
    }

    auto seek_audio_milliseconds(std::int64_t milliseconds)
        -> compose_action_outcome_t override {
        commands.invalidate_playing_seek_records();
        const auto result = preview_state.seek_audio_milliseconds(
            milliseconds, session.history.document, session.workspace,
            audition_output, preview_session,
            preview_output);
        return compose_action_outcome_t::from(result, preview_state.feedback.severity,
                                              wormedit::notification_source_t::audio, false,
                                              preview_state.feedback.accepted);
    }

    auto set_bgm_mix(wormedit::chart_id_t chart, std::span<const std::uint64_t> muted)
        -> bool override {
        if (session.workspace.selected_chart != chart)
            return false;
        preview_state.set_bgm_mix(chart, muted, preview_session);
        return true;
    }

    auto set_preview_mix(const wormedit::preview_mix_t& mix) -> bool override {
        return preview_session.set_preview_mix(mix);
    }

    auto set_layer_assist(wormedit::chart_id_t chart,
                                       std::span<const wormedit::layer_id_t> layers) -> bool override {
        return session.workspace.selected_chart == chart &&
               preview_state.set_layer_assist(chart, layers,
                                                            preview_session);
    }

    auto set_keep_pitch(bool enabled) -> bool override {
        return preview_output.set_keep_pitch(enabled);
    }

    auto set_playback_rate(wormedit::rational_t rate) -> bool override {
        return preview_output.set_playback_rate(rate);
    }

    auto is_active() const -> bool override {
        return audition_session.is_active() || is_inline_active();
    }

    auto is_preview_playing() const -> bool override {
        return preview_output.playing();
    }

    auto is_preview_paused() const -> bool override {
        return preview_state.paused;
    }

    auto preview_end_frame() const -> std::optional<std::uint64_t> override {
        return preview_state.matches_selection(session.history.document,
                                                             session.workspace)
                   ? std::optional{preview_state.compiled.value().end_frame}
                   : std::nullopt;
    }

    auto play_from_start() -> std::string override {
        commands.invalidate_playing_seek_records();
        commands.project.transport.minimap_start_frame.reset();
        const bool starting = !is_inline_active();
        const auto* compose_cursor = current_compose_cursor();
        auto result = preview_state.play_pause(
            selected_chart(session.history, session.workspace), session.history.document,
            project_sources, audition_output, preview_session,
            preview_output, std::nullopt, true);
        if (starting && preview_output.playing())
            views.inline_preview_cursor.capture(compose_cursor);
        if (preview_output.playing())
            views.inline_preview_cursor.capture_follow_anchor(session.history, compose_cursor);
        return publish_preview_feedback(std::move(result));
    }

    void stop() override {
        commands.invalidate_playing_seek_records();
        commands.project.transport.minimap_start_frame.reset();
        preview_state.stop(audition_output, preview_output);
        views.inline_preview_cursor.anchor.reset();
    }

    auto has_loop_selection() const -> bool override {
        return preview_session.has_loop_region();
    }

    // Restarts a preview that stopped on its own; play/pause would start from the cursor instead.
    auto play_at_source_frame(std::uint64_t source_frame) -> compose_action_outcome_t override {
        if (preview_output.playing() || preview_state.paused)
            return compose_action_outcome_t::blocked("Chart preview is already running.",
                                                     wormedit::notification_source_t::audio);
        const auto result = preview_state.play_pause(
            selected_chart(session.history, session.workspace), session.history.document,
            project_sources, audition_output, preview_session, preview_output, std::nullopt, false,
            source_frame);
        return compose_action_outcome_t::from(result, preview_state.feedback.severity,
                                              wormedit::notification_source_t::audio, false,
                                              preview_state.feedback.accepted);
    }

    void mute_at_next_restart(std::optional<bool> muted) override {
        preview_output.mute_at_next_restart(muted);
    }

    void cancel_restore() override {
        commands.invalidate_playing_seek_records();
        preview_state.stop(audition_output, preview_output);
        const bool restored = views.inline_preview_cursor.restore(
            session.history,
            views.project.compose_interaction_state ? &*views.project.compose_interaction_state : nullptr);
        notifications.post_transient_hint(notification_source_t::audio,
            restored ? "Chart preview stopped; cursor restored." : "Chart preview stopped.");
    }

    void service_frame(const program_preferences_t& preferences, options_runtime_t& runtime,
                       std::uint64_t expected_presentation_ns) {
        wormedit::sys::frame_timing().enter(wormedit::sys::frame_phase_t::audio_service);
        post_audio_inventory_feedback(
            project_sources.reconcile_if_needed(session.history.document),
            notifications);
        if (const auto failed =
                wormedit::sys::drain_audition_probe_failures(project_sources.registry())) {
            notifications.post(*failed);
        }
        if (const auto streaming = resident_loader.drain_report()) {
            notifications.post(*streaming);
        }
        if (const auto loading = resident_loader.drain_progress()) {
            notifications.post(*loading);
        }
        sync_layer_assist_selection();
        sync_bgm_mix_selection();
        service_audio_options(preferences.audio, runtime);
        if (const auto changed = preview_state.synchronize_timing_focus(
                commands.project.compose_view.compose_timing_focus,
                selected_chart(session.history, session.workspace), session.history.document,
                project_sources, audition_output,
                preview_session, preview_output)) {
            notifications.post(preview_state.feedback.severity,
                wormedit::notification_source_t::audio, *changed);
        }
        wormedit::sys::service_audio_transport_frame(
            session.history.document, session.workspace, preview_state,
            preview_session, audition_output,
            preview_output, commands.project.transport.preview_playhead_absolute_row,
            notifications, expected_presentation_ns);
        service_scrub_audio(preferences.editor.scrub_audio_on_scroll);
        hold_scrolled_playhead();
        wormedit::sys::frame_timing().restore(wormedit::sys::frame_phase_t::count);
        waveform_runtime.service(
            session.history.document, session.workspace, views.project.compose_scene_cache,
            views.project.compose_interaction_state ? &*views.project.compose_interaction_state : nullptr);
        views.project.compose_scene_cache.timing.fit_waveform =
            waveform_runtime.waveform_analysis();
        views.project.compose_scene_cache.timing.fit_waveform_asset =
            waveform_runtime.waveform_asset();
        views.project.compose_scene_cache.timing.fit_onsets =
            waveform_runtime.compose_onsets();
    }

    void initialize(const audio_preferences_t& preferences, options_runtime_t& runtime) {
        resident_samples.set_listener(
            [this](audio::resident_snapshot_ptr_t snapshot) {
                audition_transport.set_resident_snapshot(snapshot);
                preview_transport.set_resident_snapshot(std::move(snapshot));
            });
        resident_loader.set_head_cache(&preview_cache);
        project_sources.probe_scheduler = &audition_probe_scheduler;
        project_sources.resident_loader = &resident_loader;
        project_sources.notifications = &notifications;
        project_sources.hitsounds.environment.bundle_directory =
            std::filesystem::path{SDL_GetBasePath()} / "assets/hitsounds";
        project_sources.audition_output = &audition_output;
        project_sources.preview_output = &preview_output;
        project_sources.waveform = &waveform_runtime;
        project_sources.preview = &preview_state;
        reconcile_sources(false);
        options.refresh_devices(runtime);
        service_audio_options(preferences, runtime);
    }

    void bind_commands() {
        commands.metronome = &metronome;
        metronome.attach_session(preview_session, preview_output.available());
        commands.preferences.transport_keep_pitch_available = preview_output.available();
        commands.bookmarks.workspace = &session.workspace;
        commands.bookmarks.preview_output = &preview_output;
        commands.bookmarks.preview = &preview_state;
        commands.bind_transport(this);
    }
    void reconcile_sources(bool stop_on_change) {
        post_audio_inventory_feedback(
            project_sources.reconcile(session.history.document, session.project_identity.asset_base,
                                      stop_on_change),
            notifications);
    }
    auto preview_frame_from_source(std::uint64_t frame) const -> std::uint64_t override {
        return preview_state.collapsed_frame(frame);
    }
    void set_keysound_budget(std::size_t mib) {
        resident_loader.set_budget_bytes(mib * 1024ULL * 1024ULL);
    }
    void apply_audio_preferences(const audio_preferences_t& preferences) {
        const auto& skin = preferences.osu_skin_directory;
        if (project_sources.hitsounds.environment.skin_directory != skin) {
            project_sources.hitsounds.environment.skin_directory = skin;
            preview_state.invalidate();
        }
        set_keysound_budget(static_cast<std::size_t>(preferences.keysound_budget_mib));
    }
    void close_outputs() {
        scrub_output.close();
        preview_output.close();
        audition_output.close();
    }
    void cancel_background_work() {
        resident_loader.cancel();
        waveform_runtime.shutdown();
    }
    auto frame_demand() const -> frame_demand_t {
        if (is_preview_playing() || audition_session.is_active())
            return frame_demand_t::every_frame("audio playback");
        // The scrub sound only stops, and playback only resumes, from per-frame updates.
        return scrub.busy() ? frame_demand_t::every_frame("scrub audio") : frame_demand_t::none();
    }
};

application_transport_t::application_transport_t(project_session_t& session,
    application_command_state_t& commands, editor_views_t& views, notification_sink_t& notifications)
    : impl_(std::make_unique<implementation_t>(session, commands, views, notifications)) {}

application_transport_t::~application_transport_t() = default;

auto application_transport_t::sources() -> project_audio_sources_t& { return impl_->project_sources; }
auto application_transport_t::waveform() -> runtime::waveform_analysis_t& { return impl_->waveform_runtime; }
auto application_transport_t::preview_state() -> runtime::chart_preview_t& { return impl_->preview_state; }
auto application_transport_t::preview_bridge() -> audio::preview_transport_bridge_t& { return impl_->preview_bridge; }
auto application_transport_t::preview_output() -> sdl_preview_output_t& { return impl_->preview_output; }
auto application_transport_t::preview_session() -> audio::preview_session_t& { return impl_->preview_session; }
auto application_transport_t::audition_session() -> audio::audition_session_t& { return impl_->audition_session; }
auto application_transport_t::object_audition() -> audio::object_audition_controller_t& { return impl_->object_audition; }
auto application_transport_t::audition_output() -> sdl_audition_output_t& { return impl_->audition_output; }
auto application_transport_t::probe_scheduler() -> task_scheduler_t& { return impl_->audition_probe_scheduler; }

void application_transport_t::initialize(const audio_preferences_t& preferences, options_runtime_t& runtime) {
    impl_->initialize(preferences, runtime);
}

void application_transport_t::bind_commands() { impl_->bind_commands(); }

void application_transport_t::reconcile_sources() { impl_->reconcile_sources(true); }

void application_transport_t::refresh_options_request(const ui::options_action_t& action, options_runtime_t& runtime) {
    impl_->refresh_options_request(action, runtime);
}

void application_transport_t::service_frame(const program_preferences_t& preferences, options_runtime_t& runtime,
                                            std::uint64_t expected_presentation_ns) {
    impl_->service_frame(preferences, runtime, expected_presentation_ns);
}

void application_transport_t::set_keysound_budget(std::size_t mib) { impl_->set_keysound_budget(mib); }

auto application_transport_t::sync_hitsound_monitoring(bool enabled) -> std::string {
    return impl_->sync_hitsound_monitoring(enabled);
}

void application_transport_t::apply_audio_preferences(const audio_preferences_t& preferences) {
    impl_->apply_audio_preferences(preferences);
}

void application_transport_t::close_outputs() { impl_->close_outputs(); }
void application_transport_t::cancel_background_work() { impl_->cancel_background_work(); }

auto application_transport_t::frame_demand() const -> frame_demand_t { return impl_->frame_demand(); }

auto application_transport_t::selected_waveform_rate() const -> std::optional<std::uint32_t> {
    const auto& analysis = impl_->waveform_runtime.waveform_analysis();
    const auto asset = impl_->waveform_runtime.waveform_asset();
    if (analysis && analysis->waveform && asset && impl_->session.workspace.transport.audio_asset == asset)
        return analysis->waveform->sample_rate;
    return std::nullopt;
}

} // namespace wormedit::sys
