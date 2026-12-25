#pragma once
#include <wormedit/core/indirect.h>
#include "sys/compose/compose_source_key.h"
#include "sys/bookmarks/bookmark_chooser_view.h"
#include "sys/compose/compose_dead_spans.h"
#include "sys/compose/compose_sv_graph.h"
#include "sys/compose/views/compose_recipe_areas.h"
#include "sys/metadata/metadata_projection_cache.h"
#include "sys/compose/views/compose_resource_presenter.h"

#include "sys/resources/sound_list_view.h"
#include "sys/resources/sound_usage_view.h"
#include "sys/notifications/projection_notification_feedback.h"
#include "ui/frontend/metadata_audio.h"
#include "ui/frontend/workspace.h"

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/audio/waveform.h>
#endif
#include <wormedit/core/bmson_lane_mode.h>
#include <wormedit/core/grid.h>
#include <wormedit/core/interaction_state.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/workspace.h>
#include <wormedit/formats/conversion.h>

#include <array>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wormedit { struct native_project_recovery_controller_view_t; }

namespace wormedit::sys {

struct application_frame_projection_context_t;
struct semantic_layer_query_caches_t;

struct compose_recipe_rows_query_t {
    compose_scene_source_key_t source;
    std::uint64_t session{}, publication{};
    recipe_id_t recipe;
    std::span<const std::uint64_t> snaps;
};
struct compose_recipe_rows_key_t {
    compose_scene_source_key_t source;
    std::uint64_t session{}, publication{};
    recipe_id_t recipe;
    std::vector<std::uint64_t> snaps;
    auto operator==(const compose_recipe_rows_key_t&) const -> bool = default;
    [[nodiscard]] auto operator==(const compose_recipe_rows_query_t& query) const -> bool {
        return source == query.source && session == query.session && publication == query.publication &&
            recipe == query.recipe && std::ranges::equal(snaps, query.snaps);
    }
    void assign(const compose_recipe_rows_query_t& query) {
        source = query.source; session = query.session; publication = query.publication; recipe = query.recipe;
        snaps.assign(query.snaps.begin(), query.snaps.end());
    }
    [[nodiscard]] static auto from(const compose_recipe_rows_query_t& query) -> compose_recipe_rows_key_t {
        compose_recipe_rows_key_t key;
        key.assign(query);
        return key;
    }
};

struct compose_resource_rows_key_t {
    const compose_resource_catalog_cache_t* catalog{};
    std::size_t catalog_generation{};
    std::optional<asset_id_t> audio_asset, visual_asset;
    std::uint64_t session_generation{};
    auto operator==(const compose_resource_rows_key_t&) const -> bool = default;
};

struct compose_branch_rows_key_t {
    workspace_shared_bms_branch_outline_t outline;
    document_session_binding_t binding;
    chart_id_t chart;
    auto operator==(const compose_branch_rows_key_t&) const -> bool = default;
};

struct compose_picker_rows_key_t {
    const sound_picker_cache_t* picker{};
    std::size_t matches_generation{};
    std::uint64_t session_generation{};
    document_stamp_t stamp;
    auto operator==(const compose_picker_rows_key_t&) const -> bool = default;
};

struct sound_slots_source_t {
    document_session_binding_t binding;
    const chart_document_t* chart{};
    std::uint16_t selected_slot{};
    std::size_t first_row{}, row_limit{};
    resource_use_filter_t use_filter{};
    auto operator==(const sound_slots_source_t&) const -> bool = default;
};
struct sound_slots_query_t {
    sound_slots_source_t source;
    std::string_view search;
};
struct sound_slots_key_t {
    sound_slots_source_t source;
    std::string search;
    auto operator==(const sound_slots_key_t&) const -> bool = default;
    auto operator==(const sound_slots_query_t& query) const -> bool {
        return source == query.source &&
               search == query.search;
    }
    void assign(const sound_slots_query_t& query) {
        source = query.source;
        search = query.search;
    }
    [[nodiscard]] static auto from(const sound_slots_query_t& query) -> sound_slots_key_t {
        sound_slots_key_t key;
        key.assign(query);
        return key;
    }
};

struct bookmark_chooser_key_t {
    document_session_binding_t binding;
    chart_id_t chart;
    std::size_t first_row{}, row_limit{};
    std::array<char, 256> query{};
    bookmark_sort_t sort{};
    bool descending{}, has_bounded_clock{};
    auto operator==(const bookmark_chooser_key_t&) const -> bool = default;
};

struct output_group_key_t {
    document_session_binding_t binding;
    chart_id_t chart;
    bool project_wide{};
    auto operator==(const output_group_key_t&) const -> bool = default;
};

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
struct audio_waveform_rows_key_t {
    const void* waveform{};
    std::uint64_t begin_frame{};
    double frames_per_pixel{};
    std::uint32_t pixel_width{};
    std::uint64_t detail_generation{};
    auto operator==(const audio_waveform_rows_key_t&) const -> bool = default;
};
#endif

struct compose_form_selection_t {
    song_id_t project;
    chart_id_t chart;
    std::uint64_t revision{};
    recipe_id_t recipe;
    std::uint64_t session_generation{};
    auto operator==(const compose_form_selection_t&) const -> bool = default;
};

struct compose_recipe_form_source_t {
    compose_form_selection_t selection;
    const chart_document_t* chart{};
    auto operator==(const compose_recipe_form_source_t&) const -> bool = default;
};

struct frontend_workspace_view_t {
    frontend_workspace_view_t();
    ~frontend_workspace_view_t();
    frontend_workspace_view_t(const frontend_workspace_view_t&);
    frontend_workspace_view_t(frontend_workspace_view_t&&) noexcept;
    auto operator=(const frontend_workspace_view_t&) -> frontend_workspace_view_t&;
    auto operator=(frontend_workspace_view_t&&) noexcept -> frontend_workspace_view_t&;

    wormedit::ui::workspace_view_t view{};
    std::vector<projection_feedback_t> projection_feedback;

    std::size_t summary_size{};
    std::vector<std::pair<std::filesystem::path, std::string>> recovery_diagnostic_paths;
    void reset();

    struct timing_marker_label_t {
        std::string short_label, detail;
        auto operator==(const timing_marker_label_t&) const -> bool = default;
    };

    struct {
        // Owner work counters distinguish retained presentation refills from
        // cached domain products and frame-only transport updates.
        std::size_t resource_rows_refills{};
        std::size_t keysound_rows_refills{};
        std::size_t branch_outline_refills{};
        std::size_t recipe_auxiliary_refills{};
        std::uint64_t bmson_rows_epoch{};
        keyed_cache_t<compose_recipe_rows_key_t, bool> recipe_rows;
        keyed_cache_t<compose_resource_rows_key_t, bool> resource_rows;
        keyed_cache_t<std::tuple<const keysound_list_view_t*, std::size_t, std::uint64_t>, bool> keysound_rows;
        keyed_cache_t<compose_branch_rows_key_t, std::size_t> branch_rows;
        keyed_cache_t<std::size_t, bool> slot_rows;
        keyed_cache_t<compose_picker_rows_key_t, bool> picker_rows;
        keyed_cache_t<document_session_binding_t, bool> sound_groups;

        struct {
            std::vector<wormedit::exact_chart_row_t> row;
        } grid;
        std::vector<std::string> recipe_area_labels;
        std::optional<compose_form_selection_t> generator_form_source;
        std::optional<compose_recipe_form_source_t> recipe_form_source;
        std::vector<std::string> dead_span_labels;
        std::vector<timing_marker_label_t> timing_marker_labels;
        compose_sound_labels_t sound_labels;
        std::optional<std::pair<compose_scene_source_key_t, std::uint64_t>> sound_labels_source;
        std::vector<std::uint64_t> visible_sound_ids;
        std::unordered_map<std::uint64_t, std::string> stem_filenames;
        keyed_cache_t<sound_slots_key_t, sound_slots_view_t> sound_slots_cache;
        std::optional<wormedit::editor_interaction_view_model_t> interaction_view;
        struct {
            std::vector<dead_span_band_t> dead_bands;
            sv_graph_t sv_graph;
            sv_graph_t speed_graph;
            recipe_graph_t recipe_graph;
            recipe_area_t recipe_preview;
        } timing_geometry;
    } compose;
    keyed_cache_t<bookmark_chooser_key_t,
        bookmark_chooser_view_t> bookmark_chooser_cache;
    keyed_cache_t<output_group_key_t, bool> output_group_binding;
    auto semantic_layer_queries() -> semantic_layer_query_caches_t&;
    wormedit::ui::keysound_dock_request_t keysound_request;
    std::uint64_t query_session_generation{};
    keyed_cache_t<std::tuple<document_stamp_t, chart_id_t, std::uint64_t>,
        std::vector<bmson_channel_resource_binding_t>> sound_lane_modes_cache;
    sound_list_cache_t sound_list_cache;
    metadata_projection_cache_t metadata_projection_cache;
    sound_usage_cache_t sound_usage_cache;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    // Audio Slices and Metadata waveform rows, bound to the waveform, the viewport (begin frame,
    // frames per pixel, pixel width) and the detail layer's generation.
    keyed_cache_t<audio_waveform_rows_key_t,
        std::vector<wormedit::ui::waveform_row_view_t>> audio_waveform_rows;
    keyed_cache_t<audio_waveform_rows_key_t, std::vector<float>> audio_overview_peaks;
#endif

    [[nodiscard]] static auto from(const workspace_view_t& source,
                                   const song_document_t& document, const std::string& status,
                                   const native_project_recovery_controller_view_t& recovery,
                                   bool recovery_scan_configured,
                                   dock_sort_t keysound_sort = dock_sort_t::natural_name,
                                   const wormedit::ui::keysound_dock_request_t& keysound_request = {},
                                   wormedit::ui::sound_usage_request_t sound_usage_request = {},
                                   wormedit::ui::bookmark_chooser_request_t bookmark_chooser_request = {},
                                   keysound_list_cache_t* keysound_cache = nullptr,
                                   const bookmark_chooser_indices_t& bookmark_indices = {},
                                   compose_resource_catalog_cache_t* resource_catalog_cache = nullptr) -> frontend_workspace_view_t;

    void refill(const workspace_view_t& source,
                                   const song_document_t& document, const std::string& status,
                                   const native_project_recovery_controller_view_t& recovery,
                                   bool recovery_scan_configured,
                                   dock_sort_t keysound_sort = dock_sort_t::natural_name,
                                   const wormedit::ui::keysound_dock_request_t& keysound_request = {},
                                   wormedit::ui::sound_usage_request_t sound_usage_request = {},
                                   wormedit::ui::bookmark_chooser_request_t bookmark_chooser_request = {},
                                   keysound_list_cache_t* keysound_cache = nullptr,
                                   const bookmark_chooser_indices_t& bookmark_indices = {},
                                   compose_resource_catalog_cache_t* resource_catalog_cache = nullptr);

    void refill(const application_frame_projection_context_t& context);

  private:
    indirect_t<semantic_layer_query_caches_t> semantic_layer_queries_;
};

} // namespace wormedit::sys
