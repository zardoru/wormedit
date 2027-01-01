#pragma once
#include <wormedit/core/indirect.h>
#include "sys/app/application_command_state.h"
#include <wormedit/core/export_cut_frames.h>
#include "sys/bms_program_runtime.h"
#include "sys/compose/compose_source_key.h"
#include <wormedit/core/lane_keys.h>
#include <wormedit/core/preview_mix.h>
#include "sys/bookmarks/bookmark_navigation.h"
#include "sys/compose/actions/compose_audition_requests.h"
#include "sys/compose/actions/compose_action_outcome.h"
#include "sys/audio/metronome.h"
#include <algorithm>
#include <wormedit/audio/playback_rate.h>

#include "sys/resources/sound_list_view.h"
#include "sys/compose/views/compose_resource_presenter.h"
#include "sys/compose/input/compose_navigation_travel.h"
#include "common/static_interval_index.h"
#include "sys/compose/compose_bgm_bar.h"
#include "sys/compose/compose_dead_spans.h"
#include "sys/compose/compose_kiai_spans.h"
#include "sys/compose/views/compose_recipe_areas.h"
#include "sys/compose/compose_speed_spans.h"
#include "sys/compose/views/recipe_form.h"
#include "sys/compose/recipe_evaluation_runtime.h"
#include "sys/compose/compose_sv_graph.h"
#include "sys/compose/actions/compose_quantize_preview.h"
#include "sys/audio/stem_waveform_window.h"
#include "ui/compose_mode.h"
#include "ui/compose_timing_geometry.h"
#include "ui/frontend/workspace_types.h"
#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/editor_scene.h>
#include <wormedit/core/bpm_editor.h>
#include <wormedit/core/audio_offset_editor.h>
#include <wormedit/core/tap_timing_apply.h>
#include <wormedit/core/interaction_queries.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/chart_clipboard.h>
#include <wormedit/core/sound_slice.h>
#include <wormedit/core/timing.h>
#include <wormedit/core/timing_lane_controller.h>
#include <wormedit/core/workspace.h>
#include <wormedit/core/preferences.h>

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/audio/waveform.h>
#include <wormedit/audio/aligned_waveform.h>
#include "sys/compose/compose_onset_snap.h"
#endif

#include <array>
#include <tuple>
#include <cstddef>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace wormedit { struct drawn_pieces_t; }

namespace wormedit::sys {
struct semantic_layer_membership_counts_t;
class generator_runtime_t;
struct frontend_workspace_view_t;
struct bmson_projection_cache_t;
struct timing_grid_state_t;
namespace compose_input_detail { struct compose_input_context_t; }
struct compose_onset_analysis_t;

struct compose_bga_move_preview_input_t {
    std::uint64_t project_id{};
    std::uint64_t chart_id{};
    std::uint64_t document_revision{};
    std::uint64_t event_id{};
    double y_pixels{};
};

// Shared pointer cell resolution for idle paint previews and note placement.
[[nodiscard]] auto resolve_compose_paint_cell(const wormedit::chart_document_t& chart,
                                              const wormedit::editor_hit_test_index_t& index,
                                              const wormedit::editor_interaction_view_model_t& view,
                                              double x, double y, double field_left,
                                              double field_width, bool downscroll,
                                              wormedit::snap_grid_t snap)
    -> std::optional<wormedit::editor_hit_target_t>;

// Virtual-tail pointer rows shared by placement and idle paint previews. A zero grid is exact.
[[nodiscard]] auto resolve_compose_virtual_row(const wormedit::chart_document_t& chart,
    const wormedit::editor_interaction_view_model_t& view, double y, bool downscroll,
    wormedit::snap_grid_t snap = {}) -> std::optional<std::uint64_t>;

inline constexpr double compose_measure_rail_width_pixels{wormedit::ui::compose_measure_rail_width};
inline constexpr std::size_t compose_timing_lane_count{wormedit::timing_lane_kind_count};
// Core scene construction work budget, independent of frontend list storage.
inline constexpr std::size_t compose_scene_grid_work_limit{16384};
inline constexpr double compose_bgm_lane_width_pixels{36.0};
inline constexpr double compose_playable_lane_width_pixels{48.0};
inline constexpr double compose_minimum_playable_field_width_pixels{160.0};
inline constexpr double compose_maximum_playable_field_width_pixels{640.0};
inline constexpr double compose_minimum_bgm_pane_width_pixels{96.0};
inline constexpr std::array<std::uint64_t, 18> chart_snap_preferences{4, 5, 6, 8, 10, 12, 16, 20, 24, 32, 40, 48, 60, 64, 80, 96, 160, 320};

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
// A bounded CPU envelope ring. Geometry and GPU textures live in the frontend.
struct envelope_projection_geometry_t {
    wormedit::chart_stamp_t stamp;
    std::uint64_t channel{}, source_generation{};
    double zoom{};
    bool detail_level{};
    std::size_t count{};
    auto operator==(const envelope_projection_geometry_t&) const -> bool = default;
    static auto from(wormedit::chart_stamp_t stamp, std::uint64_t channel,
                     std::uint64_t source_generation, double zoom, bool detail_level,
                     std::size_t count) -> envelope_projection_geometry_t {
        return {stamp, channel, source_generation, zoom, detail_level, count};
    }
};
struct envelope_projection_data_t {
    struct row_t {
        std::int64_t world_row{std::numeric_limits<std::int64_t>::min()};
        wormedit::ui::waveform_row_view_t value{};
        bool present{}, incomplete{};
    };
    std::vector<row_t> rows;
    std::optional<audio::waveform_key_t> detail_key;
    const void* detail_identity{};
    std::uint64_t availability_evictions{};
    std::size_t availability_entries{}, availability_frames{};
    std::size_t projected_rows{}, reused_rows{}, projection_calls{};
};
struct envelope_projection_source_t {
    const void* waveform{};
    envelope_projection_geometry_t geometry;
    auto operator==(const envelope_projection_source_t&) const -> bool = default;
};
struct envelope_projection_query_t {
    envelope_projection_source_t source;
    const audio::waveform_key_t& waveform_key;
};
struct envelope_projection_key_t {
    envelope_projection_source_t source;
    audio::waveform_key_t waveform_key;
    auto operator==(const envelope_projection_key_t&) const -> bool = default;
    auto operator==(const envelope_projection_query_t& query) const -> bool {
        return source == query.source &&
               waveform_key == query.waveform_key;
    }
    void assign(const envelope_projection_query_t& query) {
        source = query.source;
        waveform_key = query.waveform_key;
    }
    [[nodiscard]] static auto from(const envelope_projection_query_t& query) -> envelope_projection_key_t {
        envelope_projection_key_t key;
        key.assign(query);
        return key;
    }
};
using envelope_projection_ring_t = wormedit::keyed_cache_t<envelope_projection_key_t, envelope_projection_data_t>;

struct compose_channel_projection_key_t {
    double scroll{}, height{}, zoom{};
    std::uint64_t detail_generation{};
    bool downscroll{};
    auto operator==(const compose_channel_projection_key_t&) const -> bool = default;
};
struct compose_channel_projection_data_t {
    std::vector<wormedit::ui::waveform_row_view_t> rows;
    struct piece_t {
        std::uint64_t lane{};
        bool playable{};
        std::vector<wormedit::ui::waveform_row_view_t> rows;
    };
    std::vector<piece_t> pieces;
    std::vector<wormedit::ui::compose_stem_cut_view_t> cuts;
};
struct compose_channel_projection_t {
    wormedit::keyed_cache_t<compose_channel_projection_key_t, compose_channel_projection_data_t> view;
    envelope_projection_ring_t ring;
    void invalidate(bool clear_rows) {
        view.invalidate([clear_rows](auto& data) { if (clear_rows) data.rows.clear(); });
        ring.invalidate();
    }
};

#endif

// Owned marker text and absolute rows; viewport placement/selection stay per frame.
struct compose_timing_marker_payload_t {
    std::optional<std::uint64_t> row;
    std::uint64_t id{};
    std::size_t source_order{}, storage_order{};
    wormedit::timing_lane_kind_t lane{};
    std::string short_label, detail;
    bool fixed_initial{};
};


// Consumers retain different geometry contracts. Keep those policies explicit:
// transport uses a logical stamp; stem/paint indices own their own stamps.
enum class compose_scene_key_policy_t { projection, stem_geometry, measure_geometry,
                                        paint_occupancy, transport };


using compose_timing_payload_cache_t = wormedit::keyed_cache_t<compose_scene_source_key_t,
    std::vector<compose_timing_marker_payload_t>>;

struct compose_static_layout_key_t {
    std::uint64_t project{}, chart{}, revision{};
    double viewport_width{}, zoom{}, field_left{}, field_right{}, bgm_scroll{};
    bool bga_visible{};
    std::uint8_t bga_mask{};
    std::uint16_t timing_mask{};
    bool timing_focus{}, downscroll{}, lane_legend{};
    auto operator==(const compose_static_layout_key_t&) const -> bool = default;
    static auto from(const wormedit::ui::compose_view_t& view) -> compose_static_layout_key_t {
        return {view.project_id.value, view.chart_id.value, view.document_revision, view.viewport_width_pixels,
                view.pixels_per_standard_measure, view.playable_field_left_pixels,
                view.playable_field_right_pixels, view.bgm_horizontal_scroll_pixels,
                view.bga_lane_visible, view.bga_visible_lane_mask, view.timing_lane_visibility_mask,
                view.timing_focus, view.downscroll, view.lane_key_legend_visible};
    }
};
struct compose_static_source_key_t {
    std::size_t rebuild_count{};
    std::uint64_t style{};
    compose_static_layout_key_t layout;
    auto operator==(const compose_static_source_key_t&) const -> bool = default;
    static auto from(const wormedit::ui::compose_view_t& view, std::size_t rebuild_count,
                     std::uint64_t style) -> compose_static_source_key_t {
        return {rebuild_count, style, compose_static_layout_key_t::from(view)};
    }
};

struct compose_view_point_t {
    double x{}, y{};
    auto operator==(const compose_view_point_t&) const -> bool = default;
};

struct compose_scene_cache_t {
    compose_scene_cache_t();
    ~compose_scene_cache_t();
    compose_scene_cache_t(const compose_scene_cache_t&);
    compose_scene_cache_t(compose_scene_cache_t&&) noexcept;
    auto operator=(const compose_scene_cache_t&) -> compose_scene_cache_t&;
    auto operator=(compose_scene_cache_t&&) noexcept -> compose_scene_cache_t&;

    wormedit::lane_key_profile_cache_t lane_keys;
    auto stamp() const -> wormedit::chart_stamp_t {
        return scene.index.key() ? scene.index.key()->stamp : wormedit::chart_stamp_t{};
    }
    // The measures the last projected scene was drawn with.
    auto measure_geometry() const -> wormedit::editor_measure_geometry_t {
        return {stamp().chart, stamp().document.revision,
                scene.cached_measure_index ? &*scene.cached_measure_index : nullptr};
    }
    bool is_scene_key_current(const wormedit::song_document_t& document,
        const wormedit::chart_document_t& chart, compose_scene_key_policy_t policy = compose_scene_key_policy_t::projection) const {
        const auto binding = scene.index.key().value_or(compose_scene_source_key_t{});
        const bool logical_stamp = binding.stamp.chart == chart.id &&
                                   binding.stamp.document.revision == document.revision;
        if (policy == compose_scene_key_policy_t::transport) return logical_stamp;
        if (binding.document_identity != &document || binding.chart_identity != &chart)
            return false;
        switch (policy) {
        case compose_scene_key_policy_t::projection:
            return scene.index.has_value() && logical_stamp && binding.stamp.document.project == document.id;
        case compose_scene_key_policy_t::stem_geometry:
            return stems.stem_index.value().is_built &&
                stems.stem_index.key()->stamp == wormedit::chart_stamp_t::from(document, chart.id);
        case compose_scene_key_policy_t::measure_geometry:
            return logical_stamp;
        case compose_scene_key_policy_t::paint_occupancy:
            return scene.index.value() && scene.index.value()->chart == chart.id &&
                scene.index.value()->document_revision == document.revision;
        case compose_scene_key_policy_t::transport:
            return logical_stamp;
        }
        return false;
    }
    bool ensure_scene_key(const wormedit::song_document_t& document,
                          const wormedit::chart_document_t& chart);
    void invalidate_scene_cache();
    auto hit_test_index_for(const wormedit::chart_document_t& chart,
                            std::uint64_t document_revision)
        -> const wormedit::editor_hit_test_index_t*;
  private:
    void build_scene_index(const wormedit::song_document_t& document,
                           const wormedit::chart_document_t& chart,
                           std::optional<wormedit::editor_field_scene_index_t>& index);

  public:
    compose_navigation_travel_t navigation_travel;
    keysound_list_cache_t keysound_list_cache;
    compose_resource_catalog_cache_t resource_catalog_cache;
    // Main-loop projection cache; const view builders may populate it.
    mutable compose_timing_payload_cache_t timing_payload_cache;
    // Internal reference-projection bypass for correctness/performance probes.
    bool timing_payload_cache_enabled{true};
    struct draw_stem_source_data_t {
        std::unordered_map<std::uint64_t, bool> channel_continues;
        std::unordered_map<std::uint64_t, std::size_t> resource_lanes;
        std::unordered_map<std::uint64_t, std::size_t> explicit_stem_resources;
        std::unordered_map<std::uint64_t, std::size_t> resource_indices;
        struct label_t {
            std::string text;
            bool is_missing{};
            std::size_t piece_count{};
            bool is_sliced{};
            auto operator==(const label_t&) const -> bool = default;
            static auto from(const draw_stem_source_data_t& source,
                             const wormedit::song_document_t& document,
                             const wormedit::chart_document_t& chart,
                             ui::draw_source_t draw_source) -> label_t;
        };
        // Main-loop label projection; const map readers may populate it.
        mutable wormedit::keyed_cache_t<ui::draw_source_t, label_t> label;
    };
    using draw_stem_source_cache_t = wormedit::keyed_cache_t<
        std::tuple<const wormedit::song_document_t*, const wormedit::chart_document_t*, std::uint64_t>,
        draw_stem_source_data_t>;
    struct channel_waveform_selection_t {
        wormedit::chart_id_t chart;
        std::uint64_t revision{};
        wormedit::object_id_t bgm_event;
        wormedit::object_id_t channel;
        wormedit::object_id_t source_lane;
        wormedit::asset_id_t asset;
    };
    using selected_source_location_t = wormedit::keyed_cache_t<
        wormedit::object_id_t, std::optional<std::pair<std::size_t, std::size_t>>>;
    struct offset_fit_drag_t {
        wormedit::proposal_t<wormedit::beat_interval_drag_t> beat;
        wormedit::timing_index_t timing;
        wormedit::asset_id_t asset;
        double target_y_pixels{};
    };
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    struct stem_waveform_cache_t {
        wormedit::object_id_t channel;
        std::uint64_t source_lane{};
        wormedit::keyed_cache_t<std::tuple<const void*, std::uint64_t, std::uint64_t>,
            std::optional<wormedit::sound_slice_result_t>> slices;
        compose_channel_projection_t projection;
        struct point_ref_t {
            std::uint64_t object{}, lane{};
            bool playable{};
        };
        using point_refs_t = std::unordered_map<std::uint64_t, point_ref_t>;
        wormedit::keyed_cache_t<std::uint64_t, point_refs_t> refs;
        bool pending{}, is_selected{};
        // What this stem asks of the detail layer, set when its rows are rebuilt; the analysis
        // runtime reads it to decide which window of the audio to analyze finely.
        wormedit::asset_id_t detail_asset;
        std::optional<audio::channel_detail_demand_t> detail_demand;
    };
    struct bgm_bar_cache_t {
        struct timeline_key_t {
            compose_scene_source_key_t source;
            std::uint64_t total_frames{};
            std::uint32_t sample_rate{};
            std::shared_ptr<const export_cut_frame_timeline_t> cuts;
            auto operator==(const timeline_key_t&) const -> bool = default;
        };
        struct note_density_t {
            std::vector<double> head_seconds;
            std::uint32_t peak{};
            wormedit::keyed_cache_t<bgm_bar_range_t, std::vector<std::uint32_t>> samples;
        };
        wormedit::keyed_cache_t<
            std::tuple<audio::waveform_key_t, const void*, bgm_bar_range_t>,
            std::vector<wormedit::ui::compose_waveform_overview_row_view_t>> rows;
        wormedit::keyed_cache_t<
            std::tuple<timeline_key_t, bgm_bar_range_t>,
            std::vector<wormedit::ui::compose_bgm_bar_mark_view_t>> marks;
        wormedit::keyed_cache_t<timeline_key_t, note_density_t> note_density;
        wormedit::keyed_cache_t<std::shared_ptr<const export_cut_axis_t>,
            std::shared_ptr<const export_cut_frame_timeline_t>> chart_timeline_cuts;
    };
#endif
    // The source audio frame under the pointer, and the picture it was read from.
    struct hover_timing_snapshot_t {
        std::int64_t source_frame{};
        std::uint64_t project_id{};
        std::uint64_t chart_id{};
        std::uint64_t document_revision{};
        std::uint64_t audio_asset_id{};
        std::uint64_t total_frames{};
        std::uint32_t sample_rate{};
        bool valid{};
        bool from_minimap{};

        // Not valid when the pointer is over no audio or the view shows none.
        [[nodiscard]] static auto from(const wormedit::ui::workspace_view_t& view,
                                       const wormedit::ui::hover_source_input_t& hover) -> hover_timing_snapshot_t;
    };

    // Retained chart geometry and reusable projections share the document/chart stamp.
    struct scene_state_t {
        using note_hitsounds_t = std::unordered_map<std::uint64_t, wormedit::ui::hitsound_note_view_t>;
        wormedit::keyed_cache_t<compose_scene_source_key_t, note_hitsounds_t> note_hitsounds;
        [[nodiscard]] auto note_hitsound_accounted_bytes() const -> std::size_t {
            const auto& rows = note_hitsounds.value();
            return rows.bucket_count() * sizeof(void*) + rows.size() *
                (sizeof(note_hitsounds_t::value_type) + 4 * sizeof(void*));
        }
        wormedit::keyed_cache_t<compose_scene_source_key_t,
            std::optional<wormedit::editor_field_scene_index_t>> index;
        wormedit::editor_field_scene_window_t scene_window;
        std::uint64_t static_scene_style_generation{};
        struct static_projection_data_t {
            std::array<wormedit::common::static_interval_index_t, 5> indices;
            // Main-loop interval queries reuse this bounded output buffer.
            mutable std::vector<std::size_t> scratch;
            std::size_t accounted_bytes{};
        };
        struct static_source_data_t {
            std::shared_ptr<frontend_workspace_view_t> storage;
            std::size_t accounted_bytes{};
            // Main-loop projection builders may populate this through const storage reads.
            mutable wormedit::keyed_cache_t<std::uint64_t, static_projection_data_t> projection;
        };
        wormedit::keyed_cache_t<compose_static_source_key_t, static_source_data_t> static_source;
        std::optional<bool> static_scene_lane_legend;
        std::unordered_map<std::uint64_t, std::uint64_t> bgm_rows_by_id;
        std::vector<double> bgm_lane_widths_pixels;
        std::size_t static_projection_scanned{}, static_projection_extracted{},
            static_projection_reused_frames{};
        // Two bounded source locations, invalidated with the document/chart scene.
        selected_source_location_t selected_note_source, selected_bgm_source;
        std::size_t selected_source_scanned{}, selected_source_reused{}, paint_occupancy_scanned{};
        std::shared_ptr<const wormedit::measure_index_t> cached_measure_index;
        wormedit::keyed_cache_t<
            std::tuple<const wormedit::chart_document_t*, wormedit::chart_id_t, std::uint64_t>,
            std::variant<wormedit::editor_hit_test_index_t, wormedit::diagnostic_list_t>> hit_test_index;
        std::shared_ptr<const wormedit::editor_area_geometry_snapshot_t> area_object_geometry;
    } scene;

    struct quantize_state_t {
        quantize_preview_cache_t quantize_preview;
    } quantize;

    struct measure_state_t {
    } measures;

    struct timing_state_t {
        std::optional<proposal_t<tap_timing_apply_proposal_t>> tap_apply_proposal;
        struct tap_preview_key_t {
            wormedit::chart_id_t chart;
            std::uint64_t revision{};
            wormedit::signed_rational_t beats_per_minute, beat_zero_audio_offset_seconds;
            auto operator==(const tap_preview_key_t&) const -> bool = default;
        };
        wormedit::keyed_cache_t<tap_preview_key_t, std::optional<timing_index_t>> tap_preview_timing;
        std::optional<wormedit::timing_index_t> marker_timing_index;
        struct cut_axis_key_t {
            wormedit::song_id_t project;
            wormedit::chart_id_t chart;
            std::uint64_t revision{};
            bool timing_focus{};
            auto operator==(const cut_axis_key_t&) const -> bool = default;
        };
        wormedit::keyed_cache_t<cut_axis_key_t,
            std::shared_ptr<const wormedit::export_cut_axis_t>> cut_axis;
        std::string cut_axis_error;
        std::optional<dead_spans_view_t> dead_spans;
        std::optional<kiai_spans_view_t> kiai_spans;
        std::optional<sv_steps_view_t> sv_steps;
        std::optional<recipe_areas_view_t> recipe_areas;
        // The areas with the form's unapplied values and the drag under way.
        struct live_recipes_key_t {
            wormedit::chart_stamp_t stamp;
            std::uint64_t preview{};
            wormedit::recipe_id_t dragged;
            wormedit::position_span_t range;
            auto operator==(const live_recipes_key_t&) const -> bool = default;
        };
        wormedit::keyed_cache_t<live_recipes_key_t, recipe_areas_view_t> live_recipe_areas;
        std::optional<live_recipes_key_t> live_recipes;
        [[nodiscard]] auto shown_recipe_areas() const -> const recipe_areas_view_t* {
            if (live_recipes) return &live_recipe_areas.value();
            return recipe_areas ? &*recipe_areas : nullptr;
        }
        std::optional<speed_spans_view_t> speed_spans;
        wormedit::keyed_cache_t<wormedit::signed_rational_t,
            std::optional<wormedit::timing_index_t>> proposed_offset_timing_index;
        std::optional<wormedit::proposal_t<wormedit::beat_interval_drag_t>> beat_fit_drag;
        std::optional<wormedit::asset_id_t> beat_fit_asset;
        bool beat_fit_onset_snapped{};
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        std::shared_ptr<const audio::waveform_analysis_result_t> fit_waveform;
        std::optional<wormedit::asset_id_t> fit_waveform_asset;
        std::shared_ptr<const compose_onset_analysis_t> fit_onsets;
        compose_onset_snap_t beat_fit_onsets;
        std::optional<audio::waveform_key_t> beat_fit_onset_source;
#endif
        std::optional<offset_fit_drag_t> offset_fit_drag;
        wormedit::keyed_cache_t<std::pair<wormedit::signed_rational_t, wormedit::object_id_t>,
            std::optional<wormedit::timing_index_t>> proposed_beat_timing_index;
    } timing;

    struct stem_display_state_t {
        draw_stem_source_cache_t draw_stem_sources;
        wormedit::sys::stem_index_t stem_index;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        // One entry per BMSON stem drawn besides the selected channel (at most eight; the vector is
        // reserved up front so the view's row pointers stay valid through the frame).
        std::vector<stem_waveform_cache_t> stem_waveforms;
        std::shared_ptr<bmson_projection_cache_t> rows;
        std::size_t row_refills{};
        packed_waveform_index_t packed_waveform_index;
        audio::display_row_table_t packed_waveform_row_table;
        std::vector<stem_waveform_cache_t> packed_waveforms;
        std::vector<const wormedit::sound_channel_t*> visible_channels;
        std::vector<audio::decoded_source_binding_t> source_bindings;
        std::vector<const packed_waveform_piece_t*> visible_packed_pieces;
        std::vector<std::size_t> visible_packed_indices;
        auto stem_for(wormedit::object_id_t channel) -> stem_waveform_cache_t& {
            const auto found = std::ranges::find(stem_waveforms, channel, &stem_waveform_cache_t::channel);
            if (found != stem_waveforms.end()) return *found;
            stem_waveforms.emplace_back();
            stem_waveforms.back().channel = channel;
            return stem_waveforms.back();
        }
        // Packed display keys are BGM event ids, rather than sound-channel ids.
        auto packed_for(wormedit::object_id_t event) -> stem_waveform_cache_t& {
            const auto found = std::ranges::find(packed_waveforms, event, &stem_waveform_cache_t::channel);
            if (found != packed_waveforms.end()) return *found;
            packed_waveforms.emplace_back();
            packed_waveforms.back().channel = event;
            return packed_waveforms.back();
        }
#endif
        std::size_t visible_channel_queries{};
        std::size_t waveform_projection_calls{};
    } stems;

    struct waveform_state_t {
        std::optional<channel_waveform_selection_t> channel_waveform_selection;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        wormedit::keyed_cache_t<std::tuple<wormedit::object_id_t, const void*, std::uint64_t>,
            std::optional<wormedit::sound_slice_result_t>> channel_waveform_slices;
        // The selected channel's own ask of the detail layer (see stem_waveform_cache_t).
        wormedit::asset_id_t channel_detail_asset;
        std::optional<audio::channel_detail_demand_t> channel_detail_demand;
        compose_channel_projection_t channel_projection;
        audio::display_row_table_t waveform_row_table;
        envelope_projection_ring_t waveform_envelope_ring;
        // One bounded direct/sample-point projection. Borrowed lookup keys avoid copying
        // waveform source strings on unchanged frames.
        struct direct_projection_source_t {
            chart_stamp_t stamp;
            std::uint64_t session_generation{}, timing_fingerprint{};
            const void* waveform{};
            const void* detail{};
            const void* selected_waveform{};
            const void* timing{};
            const void* decoded_blocks{};
            double scroll{}, height{}, pixels_per_standard_measure{};
            std::uint64_t decoded_revision{};
            bool has_stable_style{};
            audio::aligned_waveform_style_t style;
            auto operator==(const direct_projection_source_t&) const -> bool = default;
        };
        struct direct_projection_query_t {
            direct_projection_source_t source;
            const audio::waveform_key_t& waveform_key;
            const audio::waveform_key_t& detail_key;
            const audio::waveform_key_t& selected_waveform_key;
        };
        struct direct_projection_key_t {
            direct_projection_source_t source;
            audio::waveform_key_t waveform_key;
            audio::waveform_key_t detail_key;
            audio::waveform_key_t selected_waveform_key;
            auto operator==(const direct_projection_key_t&) const -> bool = default;
            auto operator==(const direct_projection_query_t& query) const -> bool {
                return source == query.source &&
                       waveform_key == query.waveform_key &&
                       detail_key == query.detail_key &&
                       selected_waveform_key == query.selected_waveform_key;
            }
            void assign(const direct_projection_query_t& query) {
                source = query.source;
                waveform_key = query.waveform_key;
                detail_key = query.detail_key;
                selected_waveform_key = query.selected_waveform_key;
            }
            [[nodiscard]] static auto from(const direct_projection_query_t& query) -> direct_projection_key_t {
                direct_projection_key_t key;
                key.assign(query);
                return key;
            }
        };
        wormedit::keyed_cache_t<direct_projection_key_t,
            std::vector<wormedit::ui::waveform_row_view_t>> direct_projection;
        struct overview_data_t {
            std::shared_ptr<const wormedit::export_cut_frame_timeline_t> cut_frames;
            std::uint64_t generation{};
            std::vector<wormedit::ui::compose_waveform_overview_row_view_t> rows;
        };
        wormedit::keyed_cache_t<std::tuple<audio::waveform_key_t, const void*>, overview_data_t> overview;
        // BGM bar rows re-project only when the song window or the source changes; measure
        // marks also follow the document revision (tempo and offset edits move them).
        bgm_bar_cache_t bgm_bar;
#endif
        std::shared_ptr<const wormedit::export_cut_frame_timeline_t> waveform_cut_frames;
        std::uint64_t waveform_overview_total_frames{};
        std::uint32_t waveform_overview_sample_rate{};
        hover_timing_snapshot_t hover_timing;
    } waveform;

    struct frame_state_t {
        std::optional<wormedit::editor_interaction_view_model_t> interaction_view;
        wormedit::editor_field_scene_request_t preview_scene_request;
        std::optional<wormedit::editor_object_hover_state_t> hover;
        std::optional<compose_view_point_t> paint_pointer;
        std::optional<wormedit::ui::bgm_draw_hover_t> bgm_draw_hover;
        std::optional<wormedit::ui::recipe_drag_input_t> recipe_drag;
        std::optional<double> reading_y_pixels;
        struct bgm_draw_key_t {
            wormedit::chart_stamp_t stamp;
            wormedit::object_id_t lane;
            wormedit::resource_id_t sound;
            wormedit::local_position_t position;
            bool restarts{};
            std::optional<wormedit::bmson_source_geometry_t> geometry;
            auto operator==(const bgm_draw_key_t&) const -> bool = default;
        };
        // Where the click under the pointer would put events.
        wormedit::keyed_cache_t<bgm_draw_key_t,
            std::shared_ptr<const wormedit::result_t<wormedit::drawn_pieces_t, std::string>>> drawn_pieces;
        indirect_t<semantic_layer_membership_counts_t> semantic_layer_membership;
        std::vector<std::uint64_t> muted_bgm_lanes;
        bool focus_note_label_editor{};
        // The song has audio (decided last frame; the surface height is needed before the
        // waveform).
        bool bgm_bar_audio_seen{};
        bool viewport_autoscroll_active{};
        double viewport_autoscroll_anchor_x_pixels{};
        double viewport_autoscroll_anchor_y_pixels{};
        double viewport_autoscroll_pointer_x_pixels{};
        double viewport_autoscroll_pointer_y_pixels{};
        std::string projection_error;
        wormedit::notification_severity_t projection_error_severity{
            wormedit::notification_severity_t::error};
    } frame;

    // Ends waveform fits that began on another revision, chart or song, or that a lock now forbids.
    void drop_stale_fit_captures(const wormedit::song_document_t& document,
                                 const wormedit::workspace_controller_t& workspace, bool timing_locked,
                                 bool audio_offset_locked);
    void clear_beat_fit_capture() {
        timing.beat_fit_drag.reset();
        timing.beat_fit_asset.reset();
        timing.beat_fit_onset_snapped = false;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        timing.beat_fit_onsets = {};
        timing.beat_fit_onset_source.reset();
#endif
    }
};

auto compose_bgm_muted_lanes(const wormedit::chart_document_t& chart,
                             const bgm_lane_mix_state_t& mix) -> std::vector<std::uint64_t>;
void build_compose_bgm_muted_lanes(const wormedit::chart_document_t& chart,
                                  const bgm_lane_mix_state_t& mix,
                                  std::vector<std::uint64_t>& muted);

struct compose_horizontal_layout_t {
    double bga_pane_left_pixels{};
    double field_left_pixels{};
    double playable_field_width_pixels{};
    double bgm_pane_left_pixels{};
    double bgm_pane_width_pixels{};
    double bga_pane_width_pixels{};
    // The requested timing lanes that fit left of the BGA pane; the rest are hidden for now.
    std::uint16_t timing_lane_mask{};
};

auto compose_surface_height(int window_height, const wormedit::ui::workspace_view_t& view) -> double;
auto compose_mode_family(const wormedit::lane_layout_t& layout) -> wormedit::editor_mode_family_t;
auto compose_field_downscroll(const wormedit::chart_document_t& chart) -> bool;
auto compose_field_downscroll(const wormedit::chart_document_t& chart,
    const wormedit::editor_preferences_t& preferences) -> bool;
auto compose_project_y(long double row, double pixels_per_row, double scroll,
                       double viewport_height, bool downscroll, const wormedit::export_cut_axis_t* cut_axis = nullptr) -> double;
// Bounds source geometry to the canvas left uncovered by frontend docks.
auto compose_editor_layout_width(double viewport_width, double editor_right) -> double;
auto compose_horizontal_layout(double viewport_width_pixels, std::size_t lane_count,
                               bool has_bgm_lanes, std::size_t bga_lane_count,
                               std::uint16_t timing_lane_mask,
                               double timing_region_width_pixels = 0.0)
    -> compose_horizontal_layout_t;
auto maximum_layout_lane_count(const wormedit::chart_document_t& chart) -> std::size_t;
auto compose_physical_scancode(wormedit::physical_key_t key) -> std::uint32_t;
auto has_beat_marker_navigation(const wormedit::chart_document_t& chart) -> bool;
auto has_audio_marker_navigation(const wormedit::chart_document_t& chart) -> bool;
auto requested_snap_denominator(const application_command_state_t& application_state,
                                wormedit::chart_id_t chart) -> std::uint64_t;
// Zero (no chart, or an exact grid) keeps the remembered denominator.
void remember_snap_denominator(application_command_state_t& application_state, wormedit::chart_id_t chart,
                               std::uint64_t denominator);
auto compose_snap_preferences(const application_command_state_t& state, wormedit::chart_id_t chart)
    -> std::array<std::uint64_t, chart_snap_preferences.size() + 1>;
// The snaps the chart can represent. Remembers the chosen one while it is among them; a chart that
// cannot represent it uses the exact one-row fallback and keeps the choice.
auto refresh_timing_grid(application_command_state_t& application_state, const wormedit::chart_document_t& chart)
    -> timing_grid_state_t;


auto toggle_compose_audio_offset_lock(const wormedit::ui::request_stamp_t& request,
    const wormedit::document_history_t& history, const wormedit::workspace_controller_t& workspace,
    application_command_state_t& application, compose_scene_cache_t& cache,
    std::optional<wormedit::proposal_t<wormedit::audio_offset_drag_t>>& drag,
    std::optional<wormedit::workspace_tab_t>& drag_tab) -> std::string;

// Projects the audio fallback outcome of missing sounds into the compose view (arena-backed).
void populate_compose_keysound_fallbacks(frontend_workspace_view_t& flattened,
                                         const wormedit::document_history_t& history,
                                         const std::filesystem::path& asset_base);

inline auto compose_pixels_per_row(const wormedit::chart_document_t& chart,
                                   const wormedit::editor_interaction_view_model_t& view)
    -> double {
    return view.pixels_per_standard_measure /
           static_cast<double>(chart.divisions_per_standard_measure);
}

void populate_compose_view(frontend_workspace_view_t& flattened,
                           wormedit::document_history_t& history,
                           const wormedit::workspace_controller_t& workspace,
                           compose_scene_cache_t& cache, int window_width, int window_height,
                           std::optional<wormedit::editor_interaction_state_t>& retained_state,
                           application_command_state_t& application_state,
                           const wormedit::timing_lane_pseudonote_outcome_t* timing_stage,
                           std::span<const wormedit::local_position_t> comparison_rows = {},
                           const compose_bga_move_preview_input_t* bga_move_preview = nullptr);

} // namespace wormedit::sys
