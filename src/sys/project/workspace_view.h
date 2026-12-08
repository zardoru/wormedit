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

    struct {
        // Owner work counters distinguish retained presentation refills from
        // cached domain products and frame-only transport updates.
        std::size_t resource_rows_refills{};
        std::size_t keysound_rows_refills{};
        std::size_t branch_outline_refills{};
        std::size_t recipe_auxiliary_refills{};
        std::uint64_t bmson_rows_epoch{};
        keyed_cache_t<compose_recipe_rows_key_t, bool> recipe_rows;
        keyed_cache_t<std::tuple<const compose_resource_catalog_cache_t*, std::size_t,
            std::optional<asset_id_t>, std::optional<asset_id_t>, std::uint64_t>, bool> resource_rows;
        keyed_cache_t<std::tuple<const keysound_list_view_t*, std::size_t, std::uint64_t>, bool> keysound_rows;
        keyed_cache_t<std::tuple<workspace_shared_bms_branch_outline_t, const song_document_t*, chart_stamp_t, std::uint64_t>, std::size_t> branch_rows;
        keyed_cache_t<std::size_t, bool> slot_rows;
        keyed_cache_t<std::tuple<const sound_picker_cache_t*, std::size_t, std::uint64_t, document_stamp_t>, bool> picker_rows;
        keyed_cache_t<std::tuple<const song_document_t*, document_stamp_t, std::uint64_t>, bool> sound_groups;

        struct {
            std::vector<wormedit::exact_chart_row_t> row;
        } grid;
        std::vector<std::string> recipe_area_labels;
        std::optional<std::tuple<song_id_t, chart_id_t, std::uint64_t, recipe_id_t, std::uint64_t>> generator_form_source;
        std::optional<std::tuple<song_id_t, chart_id_t, std::uint64_t, recipe_id_t, std::uint64_t, const chart_document_t*>> recipe_form_source;
        std::vector<std::string> dead_span_labels;
        std::vector<std::pair<std::string, std::string>> timing_marker_labels;
        std::unordered_map<std::uint64_t, std::pair<std::string, std::string>> sound_labels;
        std::optional<std::pair<compose_scene_source_key_t, std::uint64_t>> sound_labels_source;
        std::vector<std::uint64_t> visible_sound_ids;
        std::unordered_map<std::uint64_t, std::string> stem_filenames;
        keyed_cache_t<std::tuple<const song_document_t*, document_stamp_t, std::uint64_t, const chart_document_t*, std::string, std::uint16_t,
            std::size_t, std::size_t, resource_use_filter_t>, sound_slots_view_t> sound_slots_cache;
        std::optional<wormedit::editor_interaction_view_model_t> interaction_view;
        struct {
            std::vector<dead_span_band_t> dead_bands;
            sv_graph_t sv_graph;
            sv_graph_t speed_graph;
            recipe_graph_t recipe_graph;
            recipe_area_t recipe_preview;
        } timing_geometry;
    } compose;
    keyed_cache_t<std::tuple<const song_document_t*, document_stamp_t, chart_id_t,
        std::uint64_t, std::size_t, std::size_t, std::array<char, 256>, bookmark_sort_t, bool, bool>,
        bookmark_chooser_view_t> bookmark_chooser_cache;
    keyed_cache_t<std::tuple<const song_document_t*, document_stamp_t, chart_id_t,
        std::uint64_t, bool>, bool> output_group_binding;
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
    keyed_cache_t<std::tuple<const void*, std::uint64_t, double, std::uint32_t, std::uint64_t>,
        std::vector<wormedit::ui::waveform_row_view_t>> audio_waveform_rows;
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
