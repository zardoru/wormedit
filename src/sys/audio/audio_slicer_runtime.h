#pragma once
#include "ui/frontend/audio_slicer.h"
#include "ui/frontend/file_jobs.h"
#include <wormedit/core/async_job.h>
#include <wormedit/core/audio_slicer.h>
#include <wormedit/core/job_progress.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/sound_import.h>
#include <wormedit/core/workspace.h>
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/audio/slice_content.h>
#endif

namespace wormedit::ui { struct audio_slices_view_t; }

namespace wormedit::sys {
// The cuts for one sound. `chart` supplies the grid unless the settings type a tempo.
[[nodiscard]] auto build_audio_slicer_plan(const ui::audio_slicer_settings_t&, const chart_document_t* chart,
    std::uint32_t rate, std::uint64_t frames) -> result_t<audio_slice_plan_t, std::string>;

struct audio_slicer_request_t {
    ui::audio_slicer_settings_t settings;
    std::filesystem::path source, project_directory, relative_directory;
    std::vector<audio_slice_range_t> cuts;
    // The chart row of each cut; empty when the slices are not placed in the chart.
    std::vector<std::uint64_t> cut_rows;
    chart_id_t chart;
    bool allocate_bms_ids{};
    std::shared_ptr<job_progress_t> progress;
};
struct audio_slicer_files_t {
    std::filesystem::path directory;
    bulk_sound_import_action_t import;
    bool retained{};
    ~audio_slicer_files_t();
};
using audio_slicer_job_t = async_job_t<audio_slicer_request_t,
    std::shared_ptr<audio_slicer_files_t>, chart_stamp_t>;
[[nodiscard]] auto prepare_audio_slices(const audio_slicer_request_t&, std::stop_token)
    -> audio_slicer_job_t::work_outcome_t;

namespace runtime {
class audio_slicer_t {
public:
    // The open project the view shows, and whether slicing may start now.
    struct session_t {
        const song_document_t& document;
        const std::filesystem::path& asset_base;
        bool available{};
    };

    explicit audio_slicer_t(task_scheduler_t&, notification_sink_t = notification_sink_t::muted());
    [[nodiscard]] auto is_busy() const -> bool { return job_.is_busy(); }
    void revise_draft(const ui::audio_slicer_settings_t&);
    [[nodiscard]] auto start(const song_document_t&, ui::audio_slicer_plan_key_t,
        chart_id_t selected_chart, const std::filesystem::path&) -> async_job_start_outcome_t;
    void poll(document_history_t&, workspace_controller_t&);
    void cancel();
    void populate(ui::audio_slices_view_t&, const session_t&);
    [[nodiscard]] auto view() const -> ui::file_job_view_t;
private:
    notification_sink_t notifications_;
    audio_slicer_job_t job_;
    std::shared_ptr<job_progress_t> progress_;
    struct source_t {
        [[nodiscard]] static auto from(const ui::audio_slices_view_t&) -> source_t;
        chart_stamp_t chart;
        resource_id_t resource;
        asset_id_t asset;
        std::uint32_t rate{};
        std::uint64_t frames{};
        auto operator==(const source_t&) const -> bool = default;
    };
    void rebuild_plan(const source_t&, const song_document_t&);
    [[nodiscard]] auto places_in(const chart_document_t* chart) const -> bool;
    [[nodiscard]] auto plan_message(const session_t&) const -> std::string;
    [[nodiscard]] auto sound_count() const -> std::size_t;
    // Why the read sound cannot become keysounds with these settings; empty when it can.
    [[nodiscard]] auto content_problem() const -> std::string;
    void populate_pieces(ui::audio_slicer_view_t&) const;

    ui::audio_slicer_settings_t draft_;
    source_t source_;
    std::uint64_t generation_{};
    std::optional<ui::audio_slicer_plan_key_t> plan_key_;
    audio_slice_plan_t plan_;
    std::string plan_error_;
    // WAV IDs left in a BMS chart; other charts have no such limit.
    std::optional<std::size_t> free_ids_;
    bool available_{};

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    // Reads the sound in the background, so the plan can say which cuts are worth a file.
    struct content_request_t {
        std::filesystem::path source;
        std::vector<audio_slice_range_t> cuts;
        bool skip_silence{}, reuse_repeats{}, join_held{};
        auto operator==(const content_request_t&) const -> bool = default;
    };
    using content_job_t = async_job_t<content_request_t, audio::slice_content_t, std::uint64_t>;
    static auto read_content(const content_request_t&, std::stop_token) -> content_job_t::work_outcome_t;
    void refresh_content(const session_t&);

    content_job_t content_job_;
    std::optional<content_request_t> content_request_; // the plan content_ describes or is being read for
    std::shared_ptr<const audio::slice_content_t> content_;
    std::string content_error_;
#endif
};
}
}
