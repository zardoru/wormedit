#pragma once
#include "sys/compose/compose_clipboard_workflow.h"
#include "sys/compose/actions/compose_quantize_state.h"
#include "sys/bms_program_runtime.h"
#include "sys/bookmarks/bookmark_navigation.h"
#include "sys/compose/actions/compose_audition_requests.h"
#include "sys/compose/actions/compose_action_outcome.h"
#include "sys/audio/metronome.h"
#include "sys/compose/compose_bgm_bar.h"
#include "sys/compose/views/recipe_form.h"
#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/player_preview.h>
#include <wormedit/core/timing_lane_controller.h>
#include <wormedit/core/lane_keys.h>
#include <wormedit/core/preview_mix.h>
#include <wormedit/core/preferences.h>
#include <wormedit/audio/playback_rate.h>
#include <wormedit/core/interaction_state.h>
#include "ui/compose_timing_geometry.h"
#include "ui/compose_mode.h"
#include "ui/frontend/frame_input.h"
#include "ui/frontend/targeted_action.h"
#include "ui/frontend/timing_preview.h"
#include <chrono>
#include <functional>
#include <set>
#include <tuple>
#include <unordered_map>
namespace wormedit::sys { class recipe_evaluation_runtime_t; }
namespace wormedit::sys {
class generator_runtime_t;
namespace compose_input_detail { struct compose_input_context_t; }
enum class external_player_action_t;
enum class paint_tool_t { none, note, semantic_layer, resource };
// A BMSON marker operation may revise or finish its own draft and razor capture.
enum class compose_gesture_exception_t { none, bmson_markers };

// Command-facing transport. Inert defaults serve builds without audio and let
// a focused test fake implement only the operations it exercises.
class transport_commands_t {
public:
    virtual ~transport_commands_t() = default;
    virtual auto is_active() const -> bool = 0;
    virtual auto is_preview_playing() const -> bool { return false; }
    virtual auto is_preview_paused() const -> bool { return false; }
    auto is_inline_active() const -> bool { return is_preview_playing() || is_preview_paused(); }
    virtual auto preview_end_frame() const -> std::optional<std::uint64_t> { return std::nullopt; }
    virtual auto preview_frame_from_source(std::uint64_t frame) const -> std::uint64_t {
        return frame;
    }
    virtual auto play_pause() -> std::string { return {}; }
    virtual auto play_from_start() -> std::string { return {}; }
    virtual void stop() {}
    virtual void cancel_restore() {}
    virtual auto seek(std::uint64_t) -> compose_action_outcome_t {
        return compose_action_outcome_t::blocked(
            "Chart preview seek is unavailable.", notification_source_t::input);
    }
    // Starts the stopped chart preview at an exact source frame (a chart position's own time).
    virtual auto play_at_source_frame(std::uint64_t) -> compose_action_outcome_t {
        return compose_action_outcome_t::blocked(
            "Chart preview is unavailable.", notification_source_t::audio);
    }
    // The mute the next preview start or seek applies while the device is paused; empty withdraws.
    virtual void mute_at_next_restart(std::optional<bool>) {}
    virtual auto audio_milliseconds() const -> std::optional<std::int64_t> { return std::nullopt; }
    virtual auto seek_audio_milliseconds(std::int64_t) -> compose_action_outcome_t {
        return compose_action_outcome_t::blocked(
            "Audio-time bookmark seek is unavailable.", notification_source_t::input);
    }
    virtual auto has_loop_selection() const -> bool { return false; }
    virtual auto set_loop_selection(chart_id_t, std::uint64_t, std::uint64_t, std::uint64_t, bool)
        -> bool { return false; }
    virtual auto set_playback_rate(rational_t) -> bool { return false; }
    virtual auto set_keep_pitch(bool) -> bool { return false; }
    virtual auto set_layer_assist(chart_id_t, std::span<const layer_id_t>) -> bool { return false; }
    virtual auto set_bgm_mix(chart_id_t, std::span<const std::uint64_t>) -> bool { return false; }
    virtual auto set_preview_mix(const preview_mix_t&) -> bool { return false; }
};

// Application-lifetime callbacks are one unit. Replacing a project resets chart state,
// while this complete bundle stays in place.
struct application_command_services_t {
    // Free-slot search: the slot the UI searches after (0 = before 01) and the reveal of the result
    // (selects it in the WAV slot list, or remembers it as the BMP search position).
    std::function<std::size_t(bool bmp)> free_slot_search_start;
    std::function<bool(worm_ui_compose_target_t, bool bmp, std::size_t slot)> reveal_free_slot;
    // The one door for UI actions that need a document target: choosers, dialogs and dock commands.
    std::function<bool(worm_ui_targeted_action_t, worm_ui_compose_target_t)> run_targeted_ui_action;
    std::function<int()> compose_left_dock_pixels;
    std::function<double(std::uint64_t, std::uint64_t, std::uint64_t)> compose_bgm_lane_width;
    std::function<std::string(external_player_action_t)> external_player;
    // Current system clipboard text, or empty when unavailable.
    std::function<std::string()> system_clipboard_text;
};

struct bgm_lane_mix_state_t {
    std::set<std::uint64_t> muted;
    std::set<std::uint64_t> solo;
};
struct application_command_state_t {
    using quantize_editor_t = compose_quantize_editor_t;
    using quantize_applied_report_t = compose_quantize_applied_report_t;
    using paste_session_t = compose_paste_session_t;
    struct bmson_marker_draft_t;
    using bmson_marker_draft_proposal_t = wormedit::proposal_t<bmson_marker_draft_t>;
    using bmson_marker_draft_outcome_t = wormedit::proposal_outcome_t<bmson_marker_draft_t,
        wormedit::chart_stamp_t, std::optional<wormedit::diagnostic_t>>;
    struct bmson_marker_draft_t {
        wormedit::object_id_t reference;
        std::vector<wormedit::bmson_sound_marker_insertion_t> markers;
        [[nodiscard]] auto has_position(wormedit::local_position_t position) const -> bool;

        [[nodiscard]] static auto propose(const wormedit::document_history_t& history,
            const wormedit::editor_interaction_state_t& state, wormedit::object_id_t reference,
            std::span<const wormedit::bmson_sound_marker_insertion_t> markers)
            -> bmson_marker_draft_outcome_t;
        [[nodiscard]] static auto revise(const wormedit::document_history_t& history,
            const wormedit::editor_interaction_state_t& state,
            std::optional<bmson_marker_draft_proposal_t>& previous, wormedit::object_id_t reference,
            std::span<const wormedit::bmson_sound_marker_insertion_t> markers)
            -> bmson_marker_draft_outcome_t;
        // Input routing checked the capture and native scratch validation prepared these markers.
        [[nodiscard]] auto revise(wormedit::chart_stamp_t captured,
            std::vector<wormedit::bmson_sound_marker_insertion_t> prepared)
            -> bmson_marker_draft_outcome_t;
    };
    static_assert(wormedit::staged_proposal<bmson_marker_draft_t,
        std::tuple<const wormedit::document_history_t&, const wormedit::editor_interaction_state_t&,
            wormedit::object_id_t, std::span<const wormedit::bmson_sound_marker_insertion_t>>,
        std::tuple<const wormedit::document_history_t&, const wormedit::editor_interaction_state_t&,
            std::optional<bmson_marker_draft_proposal_t>&, wormedit::object_id_t,
            std::span<const wormedit::bmson_sound_marker_insertion_t>>,
        wormedit::chart_stamp_t, std::optional<wormedit::diagnostic_t>>);
    static_assert(wormedit::staged_proposal<bmson_marker_draft_t,
        std::tuple<const wormedit::document_history_t&, const wormedit::editor_interaction_state_t&,
            wormedit::object_id_t, std::span<const wormedit::bmson_sound_marker_insertion_t>>,
        std::tuple<wormedit::chart_stamp_t, std::vector<wormedit::bmson_sound_marker_insertion_t>>,
        wormedit::chart_stamp_t, std::optional<wormedit::diagnostic_t>>);
    struct bmson_razor_stroke_t;
    using bmson_razor_stroke_proposal_t = wormedit::proposal_t<bmson_razor_stroke_t>;
    using bmson_razor_stroke_outcome_t = wormedit::proposal_outcome_t<bmson_razor_stroke_t>;
    struct bmson_razor_stroke_t {
        wormedit::object_id_t reference;
        wormedit::snap_grid_t snap;
        wormedit::local_position_t last_position;

        // A token exists only after its marker owner staged this exact pulse.
        [[nodiscard]] static auto propose(const wormedit::document_history_t& history,
            wormedit::chart_id_t chart, const bmson_marker_draft_proposal_t* markers,
            wormedit::object_id_t reference, wormedit::snap_grid_t snap,
            wormedit::local_position_t position) -> bmson_razor_stroke_outcome_t;
        // The input controller already validated the path and acknowledged its marker segment.
        [[nodiscard]] auto revise(wormedit::chart_stamp_t captured,
            wormedit::local_position_t prepared_position) -> bmson_razor_stroke_outcome_t;
    };
    static_assert(wormedit::staged_proposal<bmson_razor_stroke_t,
        std::tuple<const wormedit::document_history_t&, wormedit::chart_id_t,
            const bmson_marker_draft_proposal_t*, wormedit::object_id_t, wormedit::snap_grid_t,
            wormedit::local_position_t>,
        std::tuple<wormedit::chart_stamp_t, wormedit::local_position_t>>);
    struct bga_draw_stroke_t;
    using bga_draw_stroke_proposal_t = wormedit::proposal_t<bga_draw_stroke_t>;
    using bga_draw_stroke_outcome_t = wormedit::proposal_outcome_t<bga_draw_stroke_t>;
    struct bga_draw_stroke_t {
        std::optional<wormedit::resource_id_t> resource;
        bool erase{};
        uint64_t last_row{};
        wormedit::measure_index_t geometry;
        std::vector<wormedit::bga_stroke_target_t> targets;
        std::set<std::pair<uint64_t, visual_event_kind_t>> visited;

        [[nodiscard]] static auto propose(const wormedit::ui::compose_input_action_t& input,
            const compose_input_detail::compose_input_context_t& context,
            const wormedit::chart_document_t& chart,
            bool erase) -> bga_draw_stroke_outcome_t;
        [[nodiscard]] static auto is_lane_valid(const wormedit::ui::compose_input_action_t& input) -> bool;
        [[nodiscard]] auto revise(wormedit::chart_stamp_t captured,
            const wormedit::ui::compose_input_action_t& input, const wormedit::chart_document_t& chart,
            const wormedit::editor_interaction_state_t& state, std::optional<uint64_t> row,
            bool is_beginning) -> bga_draw_stroke_outcome_t;
    };
    static_assert(wormedit::staged_proposal<bga_draw_stroke_t,
        std::tuple<const wormedit::ui::compose_input_action_t&,
            const compose_input_detail::compose_input_context_t&, const wormedit::chart_document_t&, bool>,
        std::tuple<wormedit::chart_stamp_t, const wormedit::ui::compose_input_action_t&,
            const wormedit::chart_document_t&, const wormedit::editor_interaction_state_t&,
            std::optional<uint64_t>, bool>>);
    struct minimap_start_frame_t {
        wormedit::chart_id_t chart;
        std::uint64_t revision{};
        wormedit::local_position_t cursor;
        std::uint64_t frame{};
        double cursor_subrow{};
    };
    // The target of the last playing playhead skip (wheel notch or step), for the same reason.
    struct playhead_skip_record_t {
        wormedit::chart_id_t chart{};
        std::uint64_t row{};
        bool forward{};
        std::chrono::steady_clock::time_point at;
    };

    // Where pixel scrolling holds the playing playhead. While the gesture lasts this row, not the
    // audio clock, is the playhead; hold_scrolled_playhead resumes playback here and clears it.
    struct playhead_scroll_record_t {
        wormedit::chart_id_t chart{};
        double row{};
        std::chrono::steady_clock::time_point at;
    };

    application_command_services_t services;

    void bind_transport(transport_commands_t* transport) { transport_ = transport; }
    [[nodiscard]] auto has_transport() const -> bool { return transport_ != nullptr; }
    [[nodiscard]] auto transport() -> transport_commands_t& {
        return transport_ ? *transport_ : unavailable_transport();
    }
    [[nodiscard]] auto transport() const -> const transport_commands_t& {
        return transport_ ? *transport_ : unavailable_transport();
    }

private:
    static auto unavailable_transport() -> transport_commands_t& {
        struct unavailable_t final : transport_commands_t {
            auto is_active() const -> bool override { return false; }
        };
        static unavailable_t unavailable;
        return unavailable;
    }
    transport_commands_t* transport_{};

public:
    bookmark_navigation_t bookmarks;
    metronome_t* metronome{};
    [[nodiscard]] auto metronome_settings() const -> metronome_settings_t {
        return metronome ? metronome->settings() : metronome_settings_t{};
    }
    // Session-only playback mix, like the BGM lane mix; never saved with the project.
    wormedit::preview_mix_t preview_mix;
    struct preferences_t {
        wormedit::lane_key_preferences_t lane_keys;
        wormedit::default_lane_keys_t default_lane_keys;
        // Editor placement audition is distinct from Sounds-panel preview-on-click.
        wormedit::editor_preferences_t editor_preferences;
        bool minimap_click_moves_paused_playhead{};
        std::size_t transport_rate_index{static_cast<std::size_t>(wormedit::audio::playback_rate_id_t::normal)};
        bool transport_keep_pitch{};
        bool transport_keep_pitch_available{};
        bool timing_settings_visible{};
    } preferences;
    // Resolved from display preferences and the field skin, outside the project lifetime.
    wormedit::editor_scratch_presentation_t scratch_on_right;
    // Whether the system clipboard holds BMSE or iBMSC text; refreshed when the clipboard changes.
    bool system_clipboard_has_bms_editor_text{};

    struct project_t {
        bms_program_runtime_t bms_program;
        compose_auditions_t auditions;

        struct sound_selection_state_t {
            // Fresh per-frame source context, stamped to prevent cross-chart/stale hover reuse.
            std::optional<wormedit::chart_id_t> sound_selection_chart;
            std::uint64_t sound_selection_revision{};
            std::optional<wormedit::object_id_t> sound_selection_hover;
            std::vector<wormedit::resource_id_t> sound_selection_dock;
        } sound_selection;

        struct feedback_state_t {
        } feedback;

        compose_clipboard_workflow_t clipboard;
        compose_quantize_state_t quantize;

        struct compose_gesture_state_t {
            std::optional<bmson_marker_draft_proposal_t> bmson_marker_draft;
            std::optional<bmson_razor_stroke_proposal_t> bmson_razor_stroke;
            std::optional<bga_draw_stroke_proposal_t> bga_draw_stroke;
            ui::draw_source_t draw_source;
            [[nodiscard]] auto is_paint_tool(paint_tool_t tool) const -> bool {
                return paint_tool_ == tool;
            }
            void set_paint_tool(paint_tool_t tool) { paint_tool_ = tool; }
            void clear_paint_tool(paint_tool_t tool) {
                if (is_paint_tool(tool)) set_paint_tool(paint_tool_t::none);
            }
            [[nodiscard]] auto can_paint(const wormedit::song_document_t& document,
                const wormedit::editor_interaction_state_t& state) const -> bool {
                const auto* chart = document.read_chart(state.chart);
                return chart && (sample_resource(document).has_value() ||
                    state.has_hitsound_palette(chart->source_family));
            }
            [[nodiscard]] auto sample_resource(const wormedit::song_document_t& document) const
                -> std::optional<wormedit::resource_id_t> {
                if (!draw_source.is_sound()) return std::nullopt;
                wormedit::document_command_result_t eligibility;
                if (!wormedit::validate_resource_role(document, draw_source.id, wormedit::resource_role_t::sample, eligibility))
                    return std::nullopt;
                return draw_source.id;
            }

            void clear_bmson_marker_draft() {
                bmson_marker_draft.reset();
                bmson_razor_stroke.reset();
            }

        private:
            paint_tool_t paint_tool_{paint_tool_t::none};
        } compose_gesture;

        [[nodiscard]] auto has_active_gesture(const wormedit::editor_interaction_state_t* state,
            compose_gesture_exception_t exception = compose_gesture_exception_t::none) const -> bool {
            const bool markers_active = exception != compose_gesture_exception_t::bmson_markers &&
                (compose_gesture.bmson_marker_draft || compose_gesture.bmson_razor_stroke);
            return (state && state->is_pending()) || compose_gesture.bga_draw_stroke ||
                clipboard.paste_session || markers_active;
        }

        struct semantic_layer_state_t {
            bool semantic_layer_solo_active{};
            std::optional<wormedit::layer_id_t> semantic_layer_target;
            bool semantic_layer_target_none{};
            [[nodiscard]] auto effective_solo_layer(const wormedit::chart_document_t& chart) const
                -> std::optional<wormedit::layer_id_t>;

            std::optional<wormedit::chart_id_t> layer_assist_chart;
            std::vector<wormedit::layer_id_t> layer_assist_layers;
            // IDs are chart-local, so filters are stamped to their owning chart.
            std::optional<wormedit::chart_id_t> semantic_layer_filter_chart;
            std::vector<wormedit::layer_id_t> required_semantic_layer_filters;
            std::vector<wormedit::layer_id_t> excluded_semantic_layer_filters;
            std::optional<wormedit::chart_id_t> semantic_layer_palette_chart;
            std::size_t semantic_layer_palette_page{};
            std::size_t semantic_layer_first_row{};
            std::size_t semantic_layer_row_count{32};
            // Layers panel name filter and "Unlink small layers" threshold; both belong to
            // semantic_layer_palette_chart and reset when the chart changes.
            std::string semantic_layer_name_filter;
            std::size_t semantic_layer_unlink_threshold{};
            // Last Shift-click range (answered through the view) for the same chart.
            wormedit::layer_id_t semantic_layer_range_anchor;
            wormedit::layer_id_t semantic_layer_range_target;
            std::uint64_t semantic_layer_range_revision{};
            std::vector<wormedit::layer_id_t> semantic_layer_range_ids;
            wormedit::chart_id_t note_layer_menu_chart{};
            std::uint64_t note_layer_menu_revision{};
            std::size_t note_layer_menu_first_row{};
            std::size_t note_layer_menu_row_count{};
        } semantic_layer;

        struct compose_view_state_t {
            double compose_editor_right_pixels{};
            // Width the user gave the timing rows' region by dragging its edge; 0 = automatic.
            double compose_timing_region_width_pixels{};
            std::unordered_map<std::uint64_t, std::uint64_t> requested_snap_denominators;
            std::unordered_map<std::uint64_t, double> bgm_horizontal_scroll_pixels;
            std::uint16_t compose_timing_lane_visibility_mask{wormedit::default_timing_lane_mask};
            bool compose_timing_focus{};
            bool edit_snap_enabled{true};
            // Shared by the edit grid and Quantize (see wormedit::snap_grid_t).
            wormedit::quantization_space_t snap_space{wormedit::quantization_space_t::standard_measure};
            bool y_lock{false};
            // Session-only, like the bar-line time policy below: never persisted.
            bool measure_lane_visible{false};
            wormedit::bar_line_time_t bar_line_time{wormedit::bar_line_time_t::keep_song_time};
            wormedit::ui::compose_audio_analysis_mode_t audio_analysis_mode{};
            bool audio_onsets_visible{};
            bool player_preview_visible{};
            wormedit::player_preview_settings_t player_preview_settings{};
        } compose_view;

        struct bgm_state_t {
            std::unordered_map<std::uint64_t, bgm_lane_mix_state_t> bgm_lane_mix;
            // Session-only BGM bar window and pointer capture.
            bgm_bar_range_t bgm_bar_range;
            std::optional<bgm_bar_pan_override_t> bgm_bar_pan_override;
            std::optional<bgm_bar_window_capture_t> bgm_bar_window_capture;
            std::optional<bool> bgm_bar_hidden;
            bool bgm_bar_nps_visible{true};
        } bgm;

        struct generator_state_t {
            recipe_id_t selected;
            std::shared_ptr<generator_runtime_t> runtime;
        } generator;
        struct timing_recipe_state_t {
            bool timing_locked{};
            std::uint64_t kiai_selected_head{};
            std::uint64_t recipe_selected{};
            std::optional<recipe_form_outcome_t> recipe_preview;
            std::shared_ptr<recipe_evaluation_runtime_t> evaluation;
            bool audio_offset_locked{};
        } timing_recipe;

        struct transport_state_t {
            std::optional<double> preview_playhead_absolute_row;
            std::optional<minimap_start_frame_t> minimap_start_frame;
            std::optional<playhead_skip_record_t> last_playhead_skip;
            std::optional<playhead_scroll_record_t> last_playhead_scroll;
            // A continuous (touchpad) scroll moved the field this frame; scrub audio consumes it.
            bool scrub_scrolled{};
        } transport;
    } project;

    [[nodiscard]] bool audio_offset_edits_locked() const noexcept {
        return project.timing_recipe.timing_locked || project.timing_recipe.audio_offset_locked;
    }
    // Any other seek or a playback-session change breaks a repeat sequence: the next skip or
    // bookmark step must start from the live playhead.
    void invalidate_playing_seek_records() {
        bookmarks.clear_seek_record();
        project.transport.last_playhead_skip.reset();
        project.transport.last_playhead_scroll.reset();
    }
};

auto begin_compose_paste(application_command_state_t& application_state,
    const wormedit::document_history_t& history, const wormedit::editor_interaction_state_t& state,
    std::string& status) -> bool;
[[nodiscard]] inline auto compose_mode_of(const application_command_state_t& state)
    -> wormedit::ui::compose_mode_t {
    return state.project.compose_view.compose_timing_focus ? wormedit::ui::compose_mode_t::timing_focus
                                                    : wormedit::ui::compose_mode_t::full;
}

// Timing lane mask in force for drawing, hit testing, and geometry.
[[nodiscard]] inline auto effective_compose_timing_lane_mask(
    const application_command_state_t& state) -> std::uint16_t {
    return wormedit::ui::compose_effective_timing_lane_mask(
        compose_mode_of(state), state.project.compose_view.compose_timing_lane_visibility_mask);
}

inline auto toggle_transport_metronome(application_command_state_t& state) -> bool {
    return state.metronome && state.metronome->set_enabled(!state.metronome_settings().enabled);
}
inline void apply_timing_settings_action(application_command_state_t& state,
                                         const wormedit::ui::timing_settings_action_t& action) {
    if (action.toggle) state.preferences.timing_settings_visible = !state.preferences.timing_settings_visible;
    if (action.close) state.preferences.timing_settings_visible = false;
    if (!state.metronome) return;
    if (action.change_enable) static_cast<void>(state.metronome->set_enabled(action.enabled));
    if (action.change_volume) static_cast<void>(state.metronome->set_volume(action.volume));
    if (action.change_count_in) static_cast<void>(state.metronome->set_count_in(action.count_in));
}

inline void apply_preview_mix_action(application_command_state_t& state,
                                     const std::optional<wormedit::preview_mix_t>& requested) {
    if (!requested || *requested == state.preview_mix) return;
    if (state.transport().set_preview_mix(*requested)) state.preview_mix = *requested;
}

} // namespace wormedit::sys
