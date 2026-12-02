#pragma once

#if defined(WORMEDIT_HAS_AUDIO_DECODER)

#include "sys/compose/views/compose_view.h"
#include "sys/app/thread_priority.h"

#include <wormedit/audio/source_registry.h>
#include <wormedit/audio/waveform.h>
#include <wormedit/audio/aligned_waveform.h>
#include <wormedit/audio/waveform_job.h>
#include <wormedit/core/document.h>
#include <wormedit/core/workspace.h>
#include <wormedit/core/interaction_state.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/task_graph.h>

#include <atomic>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace wormedit::sys {
struct compose_audio_analysis_t;
struct compose_audio_detail_job_t;
struct compose_onset_analysis_t;
template <class T> struct whole_song_task_t;
}

namespace wormedit::sys::runtime {

// Completion metadata is determined from the native result, never message text.
[[nodiscard]] auto waveform_completion_notification(
    const audio::waveform_job_completion_outcome_t& completed, const char* failure_message = nullptr)
    -> std::optional<notification_post_t>;

struct stem_waveform_cache_stats_t {
    // Charge for cache-owned result/key/vector capacities and entry bookkeeping.
    // External shared snapshots and the separately bounded backing cache are separate.
    std::size_t resident_bytes{}, entries{}, evictions{}, rejected_results{};
    std::size_t backing_cached_bytes{};
};

// Owns the analysis caches and jobs used by the audio and Compose waveform views.
class waveform_analysis_t {
public:
  explicit waveform_analysis_t(audio::decoded_source_registry_t& sources,
                               audio::decoded_block_cache_t* preview_blocks = nullptr,
                               notification_sink_t sink = notification_sink_t::muted(),
                               std::size_t stem_budget_bytes = 64U * 1024U * 1024U);

  ~waveform_analysis_t();
  void shutdown() noexcept;
  [[nodiscard]] auto worker_scheduler() noexcept -> task_scheduler_t& {
      return scheduler_;
  }

    // Drop job results and cached decoded data after the registered source set changes.
    void reset_sources();

    // Request and collect the workspace and selected BMSON channel analyses.
    void service(const song_document_t& document, const workspace_controller_t& workspace,
                 compose_scene_cache_t& compose_scene_cache,
                 const editor_interaction_state_t* compose_interaction_state);
    void service_compose_stem_waveforms(const song_document_t& document,
        const workspace_controller_t& workspace, compose_scene_cache_t& compose_scene_cache,
        const editor_interaction_state_t* compose_interaction_state,
        std::span<const sound_channel_t* const> visible_stems);

    void service_compose_audio_analysis(std::optional<asset_id_t> asset,
                                        const audio::waveform_t* waveform, bool requested);
    [[nodiscard]] auto compose_audio_analysis() const noexcept -> const compose_audio_analysis_t*;
    [[nodiscard]] auto compose_audio_analysis_percent() const noexcept -> unsigned;
    [[nodiscard]] auto is_compose_audio_analysis_pending() const noexcept -> bool;
    // The song audio's spectral onsets, found once per song in the background; the beat-fit snap
    // and the onset marks fall back to the waveform's level rises until they are ready.
    void service_compose_onsets(std::optional<asset_id_t> asset, const audio::waveform_t* waveform,
                                bool requested);
    [[nodiscard]] auto compose_onsets() const noexcept
        -> const std::shared_ptr<const compose_onset_analysis_t>&;
    // A finer analysis of the frames around `window`, refreshed when the view leaves it or the
    // zoom asks for a different bin width. Runs only once the whole-song analysis exists.
    void service_compose_audio_detail(std::optional<audio::aligned_waveform_window_t> window,
                                      bool requested);
    [[nodiscard]] auto compose_audio_detail() const noexcept -> const compose_audio_analysis_t*;

    void service_compose_detail(std::optional<asset_id_t> asset,
                                std::optional<audio::aligned_waveform_window_t> window,
                                bool playing = false, double playback_rate = 1.0);
    [[nodiscard]] auto playback_style() const noexcept -> const audio::aligned_waveform_style_t* {
        return playing_detail_ ? &detail_style_ : nullptr;
    }
    [[nodiscard]] auto detail_analysis() const noexcept
        -> const std::shared_ptr<const audio::waveform_analysis_result_t>& {
        return detail_analysis_;
    }
    [[nodiscard]] auto minimap_detail(asset_id_t asset, const audio::waveform_t& overview,
        audio::aligned_waveform_window_t window) -> const audio::waveform_t*;
    [[nodiscard]] auto decoded_blocks() noexcept -> audio::decoded_block_cache_t& {
        return decoded_blocks_;
    }

    [[nodiscard]] auto waveform_job() noexcept -> audio::waveform_job_t& { return waveform_job_; }
    [[nodiscard]] auto waveform_job() const noexcept -> const audio::waveform_job_t& {
        return waveform_job_;
    }
    [[nodiscard]] auto waveform_asset() const noexcept -> const std::optional<asset_id_t>& {
        return waveform_job_asset_;
    }
    [[nodiscard]] auto waveform_analysis() const noexcept
        -> const std::shared_ptr<const audio::waveform_analysis_result_t>& {
        return waveform_analysis_;
    }
    [[nodiscard]] auto channel_waveform_job() noexcept -> audio::waveform_job_t& {
        return channel_waveform_job_;
    }
    [[nodiscard]] auto channel_waveform_job() const noexcept -> const audio::waveform_job_t& {
        return channel_waveform_job_;
    }
    [[nodiscard]] auto channel_waveform_asset() const noexcept
        -> const std::optional<asset_id_t>& {
        return channel_waveform_job_asset_;
    }
    [[nodiscard]] auto channel_waveform_analysis() const noexcept
        -> const std::shared_ptr<const audio::waveform_analysis_result_t>& {
        return channel_waveform_analysis_;
    }
    // The transport's or the selected sound's (BMSON channel in Compose, Audio Slices sound) analysis
    // of `asset`, and whether it is still running; empty for any other asset.
    struct waveform_slot_view_t {
        const audio::waveform_analysis_result_t* analysis{};
        bool pending{};
    };
    [[nodiscard]] auto analysis_of(std::optional<asset_id_t> asset) const -> waveform_slot_view_t;
    // The finished analysis of a BMSON stem asset other than the selected channel's, if any.
    [[nodiscard]] auto stem_waveform_analysis(asset_id_t asset) const
        -> std::shared_ptr<const audio::waveform_analysis_result_t>;
    [[nodiscard]] auto stem_waveform_cache_stats() const -> stem_waveform_cache_stats_t;

    // The detail layer of one stem asset (song, stem or selected channel alike): a 32-frame
    // analysis of the window being viewed, the cached PCM, and the style the zoom selects.
    // `generation` changes whenever any of these change, so projections can key on it.
    struct stem_detail_view_t {
        std::shared_ptr<const audio::waveform_analysis_result_t> analysis;
        audio::decoded_block_cache_t* blocks{};
        audio::aligned_waveform_style_t style;
        std::uint64_t generation{};
    };
    [[nodiscard]] auto stem_detail(asset_id_t asset) -> stem_detail_view_t;
    // The sound Audio Slices or Metadata shows asks for the same detail layer, for the frames its
    // waveform covers; empty once neither shows a waveform. Serviced with the stems each frame.
    struct panel_detail_demand_t {
        asset_id_t asset;
        audio::channel_detail_demand_t demand;
    };
    void set_panel_detail_demand(std::optional<panel_detail_demand_t> demand) noexcept {
        panel_detail_demand_ = demand;
    }

private:
    bool shutdown_started_{};
    void reset_compose_audio_analysis();
    std::unique_ptr<whole_song_task_t<compose_audio_analysis_t>> compose_audio_analysis_;
    task_scheduler_t compose_audio_analysis_scheduler_{1, 1, background_scheduler_options()};
    std::unique_ptr<whole_song_task_t<compose_onset_analysis_t>> compose_onsets_;
    task_scheduler_t compose_onsets_scheduler_{1, 1, background_scheduler_options()};
    void reset_compose_audio_detail();
    void collect_compose_audio_detail();
    task_scheduler_t compose_audio_detail_scheduler_{1, 1, background_scheduler_options()};
    std::unique_ptr<compose_audio_detail_job_t> compose_audio_detail_;
    void request_selected_waveform(std::optional<asset_id_t> asset,
        audio::waveform_job_t& job, std::optional<asset_id_t>& accepted,
        std::optional<asset_id_t>& attempted, const char* failure_message);
    void report_waveform_completion(const audio::waveform_job_completion_outcome_t& completed,
                                    const char* failure_message = nullptr);
    void service_idle_detail(std::optional<asset_id_t> asset,
        std::optional<audio::aligned_waveform_window_t> window);
    [[nodiscard]] auto retained_detail_range() const
        -> std::optional<audio::aligned_waveform_detail_range_t>;
    [[nodiscard]] auto cached_detail_window(const audio::waveform_key_t& key,
        audio::aligned_waveform_window_t window) -> bool;
    void cancel_detail_worker() noexcept;
    [[nodiscard]] auto poll_detail_worker() -> std::optional<audio::waveform_job_completion_outcome_t>;
    [[nodiscard]] auto request_detail_worker(asset_id_t asset, audio::waveform_key_t key, bool samples) -> bool;
    void borrow_preview_blocks(const audio::waveform_key_t& key, std::stop_token stop);
    bool playing_detail_{};
    audio::aligned_waveform_style_t detail_style_;
    void service_workspace_waveform(const workspace_controller_t& workspace);
    void service_stem_waveforms(const song_document_t& document,
                                const workspace_controller_t& workspace,
                                compose_scene_cache_t& compose_scene_cache,
                                const editor_interaction_state_t* compose_interaction_state,
                                std::span<const sound_channel_t* const> visible_stems);
    void collect_stem_waveforms(const std::vector<asset_id_t>& wanted);
    void start_stem_waveforms(const std::vector<asset_id_t>& wanted);
    [[nodiscard]] auto stem_needs_analysis(asset_id_t asset) -> bool;
    [[nodiscard]] auto wanted_stem_assets(const song_document_t& document,
                                          const workspace_controller_t& workspace,
                                          std::optional<asset_id_t> selected_channel_asset,
                                          const editor_interaction_state_t* interaction,
                                          std::span<const sound_channel_t* const> visible_stems) const
        -> std::vector<asset_id_t>;
    void service_channel_waveform(const song_document_t& document,
                                  const workspace_controller_t& workspace,
                                  compose_scene_cache_t& compose_scene_cache,
                                  const editor_interaction_state_t* compose_interaction_state);
    [[nodiscard]] auto selected_channel_asset(
        const song_document_t& document, const workspace_controller_t& workspace,
        compose_scene_cache_t& compose_scene_cache,
        const editor_interaction_state_t* compose_interaction_state) const
        -> std::optional<asset_id_t>;

    audio::decoded_source_registry_t& sources_;
    audio::decoded_block_cache_t* preview_blocks_{};
    notification_sink_t sink_{notification_sink_t::muted()};
    std::optional<asset_id_t> attempted_waveform_asset_;
    std::optional<asset_id_t> attempted_channel_asset_;
    audio::decoded_block_cache_t coarse_blocks_;
    audio::decoded_block_cache_t decoded_blocks_{
        {.maximum_bytes = 4U * 1024U * 1024U, .maximum_frames = 524288,
         .maximum_bytes_per_asset = 2U * 1024U * 1024U, .maximum_frames_per_asset = 262144}};
    audio::waveform_cache_t waveform_cache_;
    task_scheduler_t scheduler_{2, 4, background_scheduler_options()};
    audio::waveform_job_t waveform_job_;
    audio::waveform_job_t channel_waveform_job_;
    audio::waveform_job_t detail_job_;
    audio::waveform_job_t minimap_detail_job_;
    std::optional<audio::waveform_key_t> minimap_detail_requested_;
    std::shared_ptr<const audio::waveform_analysis_result_t> minimap_detail_analysis_;
    // A waveform job keeps only its latest request, so each stem analysis running at once needs
    // its own job; the slots share the scheduler and decoded-block cache.
    struct stem_slot_t {
        stem_slot_t(audio::decoded_source_registry_t& sources, audio::decoded_block_cache_t& blocks,
                    audio::waveform_cache_t& waveforms, task_scheduler_t& scheduler)
            : job(sources, blocks, waveforms, scheduler, 1) {}
        audio::waveform_job_t job;
        std::optional<asset_id_t> asset;
    };
    static constexpr std::size_t stem_slot_count = 3;
    static constexpr std::size_t stem_detail_slot_count = 2;
    // Detail windows per asset, requested from what the visible stems ask for (their
    // `detail_demand`); the style per asset uses the same hysteresis as the song's detail.
    struct stem_detail_entry_t {
        std::shared_ptr<const audio::waveform_analysis_result_t> analysis;
        audio::aligned_waveform_style_t style;
        std::uint64_t generation{};
    };
    std::vector<std::unique_ptr<stem_slot_t>> stem_detail_slots_;
    std::map<asset_id_t, stem_detail_entry_t> stem_details_;
    std::uint64_t stem_detail_counter_{};
    std::optional<panel_detail_demand_t> panel_detail_demand_;
    void service_stem_details(const compose_scene_cache_t& cache);
    void collect_stem_details(const std::map<asset_id_t, audio::channel_detail_demand_t>& demands);
    void request_stem_detail(asset_id_t asset, const audio::channel_detail_demand_t& demand);
    std::vector<std::unique_ptr<stem_slot_t>> stem_slots_;
    struct stem_analysis_entry_t {
        std::shared_ptr<const audio::waveform_analysis_result_t> analysis;
        std::size_t bytes{};
        std::uint64_t last_viewport{};
    };
    using stem_analysis_map_t = std::map<asset_id_t, stem_analysis_entry_t>;
    stem_analysis_map_t stem_analyses_;
    std::size_t stem_budget_bytes_{};
    stem_waveform_cache_stats_t stem_cache_stats_;
    std::uint64_t stem_viewport_sequence_{};
    std::set<asset_id_t> stem_visible_, stem_budget_rejected_;
    std::map<asset_id_t, audio::audio_source_identity_t> stem_oversized_;
    void erase_stem_analysis(stem_analysis_map_t::iterator entry, bool eviction);
    auto evict_offscreen_stem_analysis() -> bool;
    void retain_stem_analysis(asset_id_t asset,
                             std::shared_ptr<const audio::waveform_analysis_result_t> analysis);
    std::set<asset_id_t> stem_attempted_;
    task_graph_handle_t detail_worker_;
    std::optional<task_id_t> detail_task_;
    std::uint64_t detail_generation_{};
    std::uint64_t worker_generation_{};
    std::optional<asset_id_t> worker_asset_;
    std::optional<asset_id_t> detail_asset_;
    std::optional<audio::waveform_key_t> detail_key_;
    std::shared_ptr<const audio::waveform_analysis_result_t> detail_analysis_;
    std::optional<asset_id_t> waveform_job_asset_;
    std::shared_ptr<const audio::waveform_analysis_result_t> waveform_analysis_;
    std::optional<asset_id_t> channel_waveform_job_asset_;
    std::shared_ptr<const audio::waveform_analysis_result_t> channel_waveform_analysis_;
};

} // namespace wormedit::sys::runtime

#endif
