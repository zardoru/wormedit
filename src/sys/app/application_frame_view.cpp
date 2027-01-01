#include <wormedit/core/rational.h>
#include "ui/frontend/runtime.h"
#include "ui/frontend/metadata_view.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/frontend/metadata_audio.h"
#include "sys/app/application_frame_view.h"
#include "sys/compose/views/compose_hover_timing.h"
#include "sys/app/frame_timing.h"

#include "sys/audio/audio_offset_actions.h"
#include "sys/audio/bmson_waveform_view.h"
#include "sys/compose/views/compose_view.h"
#include "sys/compose/views/compose_waveform_overlays.h"
#include "sys/metadata/metadata_view.h"
#include "sys/audio/waveform_view.h"
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include "sys/audio/compose_audio_analysis.h"
#include "sys/audio/preview_cursor_frame.h"
#include "sys/audio/scrub_position.h"
#endif

#include <wormedit/audio/playback_rate.h>
#include <wormedit/core/row_step.h>
#include <wormedit/window.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace wormedit::sys {
namespace {

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
void populate_compose_audio_analysis_view(const runtime::waveform_analysis_t& runtime,
                                           ui::compose_view_t& view,
                                           const audio::display_row_table_t* table,
                                           ui::compose_audio_analysis_mode_t mode) {
    view.compose_audio_analysis_pending = runtime.is_compose_audio_analysis_pending() ||
        view.waveform_analysis_pending;
    view.compose_audio_analysis_percent = runtime.compose_audio_analysis_percent();
    const auto* analysis = runtime.compose_audio_analysis();
    view.compose_audio_analysis_unavailable = !analysis && !view.compose_audio_analysis_pending;
    if (analysis && table) analysis->populate_view(view, *table, mode, runtime.compose_audio_detail());
}
#endif

void build_transport_position_view(frontend_workspace_view_t& flattened,
                                   const application_frame_projection_context_t& context,
                                   std::uint64_t source_frame) {
    auto& view = flattened.view;
    view.transport_position.reset();
    const auto& cache = context.compose_scene_cache;
    if (!context.workspace.selected_chart || !cache.scene.cached_measure_index ||
        !cache.timing.marker_timing_index || view.transport_sample_rate == 0 ||
        source_frame > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ||
        !cache.stamp().is_current(context.history.document, *context.workspace.selected_chart))
        return;
    const auto chart = context.history.read_chart(*context.workspace.selected_chart);
    const auto& measures = *cache.scene.cached_measure_index;
    if (!chart || measures.entries.empty()) return;
    auto row = cache.timing.marker_timing_index->row_at(
        {static_cast<std::int64_t>(source_frame), view.transport_sample_rate},
        chart_end_policy_t::extrapolate_tail, {.extrapolate_before_chart = true}).absolute_row;
    const auto& state = context.compose_interaction_state;
    if (!view.transport_playing && !view.transport_paused && state && state->chart == chart->id) {
        const auto cursor_row = state->cursor_canvas_row(measures);
        if (cursor_row && *cursor_row <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            row = signed_rational_t{static_cast<std::int64_t>(*cursor_row), 1};
    }
    if (!row || row->denominator == 0 ||
        row->denominator > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return;
    const auto [measure, beat] = beat_at_row(*chart, measures, *row);
    auto whole_row = row->numerator / static_cast<std::int64_t>(row->denominator);
    if (row->numerator < 0 && row->numerator % static_cast<std::int64_t>(row->denominator) != 0)
        --whole_row;
    std::optional<std::int64_t> compose_row;
    const auto* axis = state ? state->cut_axis.get() : nullptr;
    if (axis && !axis->is_empty() && whole_row >= 0)
        compose_row = static_cast<std::int64_t>(std::floor(axis->collapsed_row(whole_row)));
    std::optional<std::uint64_t> compose_measure;
    if (compose_row) {
        const auto hidden = hidden_measures_before(measures, axis, measure - 1);
        // A measure inside a cut maps onto the seam: the first visible measure after it.
        if (measure > hidden) compose_measure = measure - hidden;
    }
    view.transport_position = ui::transport_position_view_t{.source_row = whole_row, .source_measure = measure,
        .beat = beat, .compose_row = compose_row, .compose_measure = compose_measure};
}

void build_hover_timing_view(frontend_workspace_view_t& flattened, const document_history_t& history,
                          const workspace_controller_t& workspace, compose_scene_cache_t& cache) {
    auto& view = flattened.view.compose;
    view.hover_timing_valid = false;
    view.hover_timing_from_minimap = false;
    view.hover_timing_source_frame = 0;
    view.hover_timing_total_frames = 0;
    view.hover_timing_sample_rate = 0;
    view.hover_timing_label.clear();
    std::array<char, 64> timing_label{};
    const auto& hover = cache.waveform.hover_timing;
    if (!hover.valid || !workspace.selected_chart || !cache.timing.marker_timing_index ||
        !cache.scene.cached_measure_index || !view.visible || !view.scene_available ||
        view.selected_audio_asset_id.value == 0 || hover.project_id != history.document.id.value ||
        hover.chart_id != workspace.selected_chart->value ||
        hover.document_revision != history.document.revision ||
        hover.audio_asset_id != view.selected_audio_asset_id.value ||
        !((hover.total_frames == view.waveform_overview_total_frames &&
           hover.sample_rate == view.waveform_overview_sample_rate) ||
          (hover.total_frames == flattened.view.transport_end_frame &&
           hover.sample_rate == flattened.view.transport_sample_rate)))
        return;
    const auto chart = history.read_chart(*workspace.selected_chart);
    if (chart == nullptr)
        return;
    if (!format_compose_hover_timing(
            *chart, *cache.scene.cached_measure_index, *cache.timing.marker_timing_index, hover.source_frame,
            hover.sample_rate, timing_label.data(), timing_label.size()))
        return;
    view.hover_timing_source_frame = hover.source_frame;
    view.hover_timing_total_frames = hover.total_frames;
    view.hover_timing_sample_rate = hover.sample_rate;
    view.hover_timing_label = timing_label.data();
    view.hover_timing_from_minimap = hover.from_minimap;
    view.hover_timing_valid = true;
}

void build_command_settings_view(ui::workspace_view_t& view, const application_command_state_t& commands) {
    const auto& preferences = commands.preferences;
    const auto& metronome = commands.metronome_settings();
    const bool has_transport = commands.has_transport();
    view.minimap_click_moves_paused_playhead = preferences.minimap_click_moves_paused_playhead;
    view.timing_settings_visible = preferences.timing_settings_visible;
    view.transport_metronome_enabled = metronome.enabled;
    view.transport_metronome_available = metronome.available;
    view.metronome_volume = metronome.volume;
    view.metronome_count_in = metronome.count_in;
    view.transport_rate_index = static_cast<std::uint8_t>(preferences.transport_rate_index);
    view.transport_rate_id = audio::playback_rate_catalog[std::min(
        preferences.transport_rate_index, audio::playback_rate_catalog.size() - 1)].id;
    view.transport_rate_available = has_transport;
    view.transport_keep_pitch = preferences.transport_keep_pitch;
    view.transport_keep_pitch_available = preferences.transport_keep_pitch_available;
    view.compose.preview_mix = commands.preview_mix;
    view.compose.preview_mix_available = has_transport;
}

} // namespace
namespace {

#if defined(WORMEDIT_HAS_AUDIO_DECODER)

void populate_frame_minimap_density(frontend_workspace_view_t& flattened,
                                    const application_frame_projection_context_t& context) {
    if (!context.compose_interaction_state) return;
    auto& bgm = context.application_command_state.project.bgm;
    populate_compose_minimap_density(flattened, context.compose_scene_cache,
        *context.compose_interaction_state, bgm.bgm_bar_range, &bgm.bgm_bar_pan_override,
        &bgm.bgm_bar_window_capture);
}

// While stopped, the seek bar shows the Compose cursor as the playhead. Uses the previous
// frame's cached indexes, so it is absent until Compose has built a scene.
struct stopped_playhead_t {
    std::uint64_t frame{};
    std::uint64_t end_frame{};
};

auto stopped_playhead(const application_frame_projection_context_t& context)
    -> std::optional<stopped_playhead_t> {
    const auto& cache = context.compose_scene_cache;
    const auto* state = context.compose_interaction_state ? &*context.compose_interaction_state : nullptr;
    if (!state || !context.workspace.selected_chart || state->chart != *context.workspace.selected_chart ||
        state->virtual_bms_cursor_row || !cache.timing.marker_timing_index || !cache.scene.cached_measure_index ||
        cache.stamp().chart != state->chart)
        return std::nullopt;
    // The cursor's subrow keeps the exact row playback stopped on, as Compose draws it and as
    // playback restarts from it.
    const auto row = preview_cursor_row(*cache.scene.cached_measure_index, state->cursor, state->cursor_subrow);
    if (!row) return std::nullopt;
    const auto at = cache.timing.marker_timing_index->query_seconds(*row);
    const auto end = cache.timing.marker_timing_index->query_seconds(cache.timing.marker_timing_index->total_rows);
    if (!at || !end) return std::nullopt;
    // Times before the audio start clamp to frame zero, as the preview start does.
    const auto to_frame = [](signed_rational_t seconds) -> std::optional<std::uint64_t> {
        if (seconds.numerator < 0) return std::uint64_t{0};
        const auto converted = sample_frame_t::from(seconds, audio::output_sample_rate);
        return converted ? std::optional{converted->value.frame} : std::nullopt;
    };
    const auto frame = to_frame(at->value);
    const auto end_frame = to_frame(end->value);
    if (!frame || !end_frame) return std::nullopt;
    return stopped_playhead_t{*frame, std::max(*end_frame, *frame)};
}

// Stopped, the transport shows the Compose cursor on the chart preview's clock: with compiled
// export cuts that is the collapsed clock playback runs on and the seek bar seeks in.
void place_stopped_playhead(const application_frame_projection_context_t& context,
                            workspace_frame_transport_t& transport) {
    const auto stopped = stopped_playhead(context);
    if (!stopped) return;
    const auto& cuts = context.preview_state.compiled.value().cut_frames;
    const auto clock = [&](std::uint64_t source) { return cuts ? cuts->collapsed_frame(source) : source; };
    transport.frame = clock(stopped->frame);
    transport.end_frame = std::max(transport.end_frame, clock(stopped->end_frame));
    if (cuts) transport.cut_frames = &*cuts;
}

auto make_workspace_frame_transport(const application_frame_projection_context_t& context)
    -> workspace_frame_transport_t {
    const auto& preview = context.preview_state;
    const auto chart_playing = preview.playing(context.preview_session);
    workspace_frame_transport_t transport{
        .available = context.workspace.selected_chart.has_value() && context.preview_output_available,
        .playing = chart_playing,
        .paused = preview.paused,
        .sound_playing = context.audition_session.is_active(),
        // Paused, the display frame keeps the position shown when playback paused.
        .frame = preview.display_frame(context.preview_session),
        .end_frame = preview.compiled.value().end_frame,
        .sample_rate = audio::output_sample_rate};
    // Chart playback and the stopped Compose cursor use the collapsed cut clock, so the seek bar
    // keeps one scale across play and stop.
    if ((chart_playing || transport.paused) && preview.compiled.value().cut_frames)
        transport.cut_frames = &*preview.compiled.value().cut_frames;
    // The player preview draws the playhead Compose draws (a held scroll row included).
    const auto& compose_row = context.application_command_state.project.transport.preview_playhead_absolute_row;
    if ((chart_playing || transport.paused) && compose_row && *compose_row >= 0.0 &&
        preview.compiled.value().timing)
        transport.playhead_source_frame =
            scrub_source_frame_at_row(*preview.compiled.value().timing, *compose_row);
    if (!transport.playing && !transport.paused) place_stopped_playhead(context, transport);
    // Source and compose time. Playing or paused with the cut clock, `frame` is on the compose
    // clock; every other state reports source time. Timing focus plays the source clock without cuts.
    transport.time_is_source = preview.timing_focus;
    transport.source_clock_frame = transport.compose_clock_frame = transport.frame;
    const auto* axis = context.compose_interaction_state ? context.compose_interaction_state->cut_axis.get()
                                                          : nullptr;
    if (axis && !axis->is_empty()) {
        const auto frames = export_cut_frame_timeline_t::from(axis->timeline(), audio::output_sample_rate);
        if (frames.value.intervals().size() != 0) {
            const auto source = transport.source_frame();
            const auto collapsed = frames.value.collapsed_frame(source);
            transport.source_clock_frame = source;
            transport.compose_clock_frame = collapsed;
            transport.clocks_differ = source != collapsed;
        }
    }
    return transport;
}

auto prepare_frame_stems(const application_frame_projection_context_t& context,
                         const frontend_workspace_view_t& flattened)
    -> std::span<const sound_channel_t* const> {
    auto& visible = context.compose_scene_cache.stems.visible_channels;
    visible.clear();
    context.compose_scene_cache.stems.source_bindings.clear();
    if (!flattened.view.compose.visible || !flattened.view.compose.scene_available ||
        !context.workspace.selected_chart || !context.compose_interaction_state ||
        context.workspace.active_tab != workspace_tab_t::compose)
        return {};
    const auto chart = context.history.read_chart(*context.workspace.selected_chart);
    if (chart == nullptr || chart->source_family != format_family_t::bmson)
        return {};
    const auto timing_matches = context.compose_scene_cache.stamp().chart == chart->id &&
        context.compose_scene_cache.stamp().document.revision == context.history.document.revision &&
        context.compose_scene_cache.timing.marker_timing_index.has_value();
    const auto* timing = timing_matches ? &*context.compose_scene_cache.timing.marker_timing_index : nullptr;
    auto& bindings = context.compose_scene_cache.stems.source_bindings;
    context.audition_sources.bindings(context.history.document, bindings);
    const auto& measures = context.history.indices(chart->id)->measures;
    ++context.compose_scene_cache.stems.visible_channel_queries;
    indexed_visible_stem_channels(context.compose_scene_cache.stems.stem_index,
        context.history.document, *chart, context.compose_interaction_state->cursor.measure,
        stem_window_measures(flattened.view.compose.viewport_height_pixels,
                             flattened.view.compose.pixels_per_standard_measure), bindings, visible, wormedit::sys::stem_geometry_indices_t{.timing = timing,
            .measures = &measures});
    return visible;
}
#endif

// The export-cut axis Compose draws the selected chart with; the player preview collapses the same cuts.
auto compose_cut_axis(const application_frame_projection_context_t& context)
    -> std::shared_ptr<const export_cut_axis_t> {
    const auto& state = context.compose_interaction_state;
    return state && state->chart == context.workspace.selected_chart ? state->cut_axis : nullptr;
}

} // namespace

void frontend_workspace_view_t::refill(const application_frame_projection_context_t& context) {
    frame_phase_scope_t frame_projection(frame_phase_t::workspace);
    auto& flattened = *this;
    flattened.query_session_generation = context.project_session_generation;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    std::span<const sound_channel_t* const> frame_visible_stems;
#endif
    static const std::string empty_legacy_feedback;
    {
        frame_phase_scope_t flatten(frame_phase_t::workspace_flatten);
        auto& keysound_request = flattened.keysound_request;
        worm_ui_frontend_keysound_dock_request(&keysound_request);
        // The other screen with the sound list has no slots view.
        if (context.workspace.active_tab != workspace_tab_t::compose) keysound_request.slots_mode = false;
        wormedit::ui::sound_usage_request_t sound_usage_request{};
        worm_ui_frontend_sound_usage_request(&sound_usage_request);
        wormedit::ui::bookmark_chooser_request_t bookmark_request{};
        worm_ui_frontend_bookmark_chooser_request(&bookmark_request);
        const auto bookmark_indices = bookmark_chooser_indices_t::from(
            context.history, context.model, bookmark_request.open, context.compose_scene_cache);
        flattened.refill(
            context.model, context.history.document, empty_legacy_feedback,
                              context.recovery_controller.view(), context.recovery_scan_configured,
            keysound_request.sort_by_id ? dock_sort_t::bms_id : dock_sort_t::natural_name,
            keysound_request, sound_usage_request, bookmark_request,
            &context.compose_scene_cache.keysound_list_cache, bookmark_indices,
            &context.compose_scene_cache.resource_catalog_cache);
        build_command_settings_view(flattened.view, context.application_command_state);
    }

    context.application_command_state.project.bms_program.refill(flattened.view.compose.bms_program, context.history);

    workspace_frame_transport_t frame_transport;
    {
        frame_phase_scope_t frame_view(frame_phase_t::workspace_frame_view);
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        frame_transport = make_workspace_frame_transport(context);
#endif
        populate_workspace_frame_view(
            flattened,
            {
                .history = context.history,
                .workspace = context.model,
                .selected_chart = context.workspace.selected_chart,
                .timing_locked = context.application_command_state.project.timing_recipe.timing_locked,
                .audio_offset_drag = context.audio_offset_drag,
                .transport = frame_transport,
                .player_preview_presenter = context.player_preview_presenter,
                .player_preview_visible = context.application_command_state.project.compose_view.player_preview_visible,
                .player_preview_settings = context.application_command_state.project.compose_view.player_preview_settings,
                .player_preview_cut_axis = compose_cut_axis(context),
                .editor_preferences = &context.application_command_state.preferences.editor_preferences,
                .asset_base = context.asset_base,
#if defined(WORMEDIT_HAS_IMAGE_DECODER)
                .player_image_job = context.player_image_job,
#endif
#if defined(WORMEDIT_HAS_VIDEO_DECODER)
                .player_video_job = context.player_video_job,
#endif
            });
    }
    {
        frame_phase_scope_t metadata(frame_phase_t::workspace_metadata);
        populate_metadata_view_projection(flattened, context.history, context.workspace,
                                          context.asset_base, context.metadata_drop,
                                          context.metadata_asset_runtime);
    }

    flattened.view.metadata->audio_offset_locked =
        context.application_command_state.project.timing_recipe.audio_offset_locked;
    if (context.application_command_state.project.timing_recipe.audio_offset_locked) {
        flattened.view.metadata->audio_offset_editable = false;
        flattened.view.audio_slices->timing_locked = true;
    }

    int compose_window_width = 0;
    int compose_window_height = 0;
    worm_window_get_size(&context.window, &compose_window_width, &compose_window_height);
    compose_window_height += 36 - worm_ui_frontend_title_bar_height();
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    {
        frame_phase_scope_t audio_waveforms(frame_phase_t::workspace_audio_waveforms);
        wormedit::ui::audio_waveform_viewport_request_t viewport_request{};
        worm_ui_frontend_audio_waveform_viewport_request(&viewport_request);
        // Audio Slices shows the sound it inspects; Metadata shows the song audio.
        const auto shown_asset = flattened.view.audio_slices->visible
            ? context.workspace.audio_slices_asset : context.workspace.transport.audio_asset;
        const auto shown = context.waveform_runtime.analysis_of(shown_asset);
        populate_audio_waveform_views(flattened, shown.analysis, shown.pending,
                                      compose_window_width, &viewport_request,
                                      &context.waveform_runtime, shown_asset);
    }
#endif
    {
        frame_phase_scope_t timing(frame_phase_t::workspace_timing);
        if (flattened.view.compose.visible && !flattened.view.timing.visible) {
            populate_timing_view_for_compose(flattened, context.history, context.workspace,
                context.timing_scene_cache, compose_window_width, compose_window_height, context.timing_grid,
                context.timing_edit.stage_view());
        }
        flattened.view.timing.initial_bpm_editable =
            flattened.view.timing.scene_available && !context.application_command_state.project.timing_recipe.timing_locked;
    }
    {
    frame_phase_scope_t compose_controls(frame_phase_t::workspace_compose_controls);
    const auto left_dock = context.application_command_state.services.compose_left_dock_pixels
        ? context.application_command_state.services.compose_left_dock_pixels() : 0;
    populate_compose_view(flattened, context.history, context.workspace,
                          context.compose_scene_cache, std::max(0, compose_window_width - left_dock),
                          compose_window_height,
                          context.compose_interaction_state, context.application_command_state,
                          context.timing_edit.stage_view(), {}, &context.bga_move_preview);
    populate_compose_keysound_fallbacks(flattened, context.history, context.asset_base);
    }
    context.compose_scene_cache.waveform.waveform_overview_total_frames = 0;
    context.compose_scene_cache.waveform.waveform_overview_sample_rate = 0;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    const auto* compose_waveform_analysis =
        context.waveform_runtime.waveform_asset() == context.workspace.transport.audio_asset
            ? context.waveform_runtime.waveform_analysis().get()
            : nullptr;
    auto& compose = flattened.view.compose;
    const auto analysis_mode = context.application_command_state.project.compose_view.audio_analysis_mode;
    compose.can_select_audio_analysis_mode = compose.selected_audio_asset_id.value != 0;
    compose.audio_analysis_mode = analysis_mode;
    compose.audio_onsets_visible = context.application_command_state.project.compose_view.audio_onsets_visible;
    const bool inspect_audio = flattened.view.compose.visible &&
        analysis_mode != ui::compose_audio_analysis_mode_t::waveform;
    const auto* song_waveform = compose_waveform_analysis && compose_waveform_analysis->waveform
        ? &*compose_waveform_analysis->waveform : nullptr;
    context.waveform_runtime.service_compose_audio_analysis(context.workspace.transport.audio_asset,
        song_waveform, inspect_audio);
    context.waveform_runtime.service_compose_onsets(context.workspace.transport.audio_asset,
        song_waveform, flattened.view.compose.visible);
    bool compose_waveform_overview_available = false;
    {
        frame_phase_scope_t compose_waveform(frame_phase_t::workspace_compose_waveform);
        std::optional<audio::aligned_waveform_window_t> detail_window;
        if (compose_waveform_analysis && compose_waveform_analysis->waveform &&
            context.compose_scene_cache.timing.marker_timing_index && context.compose_interaction_state &&
            flattened.view.compose.visible && flattened.view.compose.scene_available) {
            detail_window = audio::aligned_waveform_window(
                *compose_waveform_analysis->waveform,
                *context.compose_scene_cache.timing.marker_timing_index,
                {.viewport_scroll_pixels =
                     context.compose_interaction_state->viewport_scroll_pixels,
                 .viewport_height_pixels = flattened.view.compose.viewport_height_pixels,
                 .pixels_per_standard_measure =
                     flattened.view.compose.pixels_per_standard_measure,
                 .cut_axis = context.compose_interaction_state->cut_axis});
        }
        const auto rate_index = std::min<std::size_t>(
            context.application_command_state.preferences.transport_rate_index,
            audio::playback_rate_count - 1);
        context.waveform_runtime.service_compose_detail(
            context.workspace.transport.audio_asset, detail_window,
            flattened.view.transport_playing, wormedit::to_double(audio::playback_rates[rate_index]));
        context.waveform_runtime.service_compose_audio_detail(detail_window, inspect_audio);
        compose_waveform_overview_available = populate_compose_waveform_projection(
            flattened, context.compose_scene_cache, compose_waveform_analysis,
            context.waveform_runtime.waveform_job().is_busy(),
            context.workspace.transport.audio_asset.has_value(),
            context.compose_interaction_state ? &*context.compose_interaction_state : nullptr,
            context.waveform_runtime.detail_analysis().get(),
            &context.waveform_runtime.decoded_blocks(), context.waveform_runtime.playback_style(),
            context.application_command_state.project.bgm.bgm_bar_range,
            &context.application_command_state.project.bgm.bgm_bar_pan_override,
            &context.application_command_state.project.bgm.bgm_bar_window_capture,
            &context.waveform_runtime);
        if (inspect_audio)
            populate_compose_audio_analysis_view(context.waveform_runtime, flattened.view.compose,
                compose_waveform_overview_available ? &context.compose_scene_cache.waveform.waveform_row_table : nullptr,
                analysis_mode);
        if (compose.audio_onsets_visible && compose.visible && compose_waveform_overview_available &&
            compose_waveform_analysis && compose_waveform_analysis->waveform)
            populate_compose_onset_view(compose, context.compose_scene_cache.waveform.waveform_row_table,
                                        *compose_waveform_analysis->waveform,
                                        context.waveform_runtime.compose_onsets().get());
    }
    {
        frame_phase_scope_t overlays(frame_phase_t::workspace_waveform_overlays);
        populate_compose_waveform_overlays(
            compose_waveform_overview_available, flattened, context.history, context.workspace,
            context.compose_scene_cache,
            context.compose_interaction_state ? &*context.compose_interaction_state : nullptr,
            context.audio_offset_drag, compose_waveform_analysis);
        populate_frame_minimap_density(flattened, context);
    }
    {
        frame_phase_scope_t source_playhead(frame_phase_t::workspace_source_playhead);
    }
    frame_visible_stems = prepare_frame_stems(context, flattened);
    context.waveform_runtime.service_compose_stem_waveforms(
        context.history.document, context.workspace, context.compose_scene_cache,
        context.compose_interaction_state ? &*context.compose_interaction_state : nullptr,
        frame_visible_stems);
    {
        frame_phase_scope_t bmson(frame_phase_t::workspace_bmson);
        populate_bmson_waveform_projection({
            .flattened = flattened,
            .history = context.history,
            .workspace = context.workspace,
            .interaction_state =
                context.compose_interaction_state ? &*context.compose_interaction_state : nullptr,
            .cache = context.compose_scene_cache,
            .audition_sources = context.audition_sources,
            .transport_waveform = {context.waveform_runtime.waveform_asset(),
                                   context.waveform_runtime.waveform_analysis()},
            .channel_waveform = {context.waveform_runtime.channel_waveform_asset(),
                                 context.waveform_runtime.channel_waveform_analysis()},
            .audition_source_generation = context.audition_source_generation,
            .stem_analysis = [&runtime = context.waveform_runtime](asset_id_t asset) {
                return runtime.stem_waveform_analysis(asset);
            },
            .visible_stems = std::span<const sound_channel_t* const>(frame_visible_stems),
            .stem_detail = [&runtime = context.waveform_runtime](asset_id_t asset) {
                auto detail = runtime.stem_detail(asset);
                return bmson_stem_detail_t{std::move(detail.analysis), detail.blocks, detail.style, detail.generation};
            },
        });
    }
#endif
    // Preserve availability from the selected audio or BGM while waveform analysis catches up.
    if (flattened.view.compose.visible) {
        context.compose_scene_cache.frame.bgm_bar_audio_seen =
            flattened.view.compose.has_bgm_events ||
            context.workspace.transport.audio_asset.has_value() ||
            flattened.view.compose.bgm_bar_rows.size() != 0 ||
            flattened.view.compose.waveform_overview_rows.size() != 0;
    }
    build_transport_position_view(flattened, context, frame_transport.source_frame());
    build_hover_timing_view(flattened, context.history, context.workspace,
                         context.compose_scene_cache);
}

} // namespace wormedit::sys
