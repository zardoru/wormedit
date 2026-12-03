#pragma once
#include "ui/frontend/preview_audio.h"
#include "ui/frontend/file_jobs.h"
#include <wormedit/core/atomic_file_storage.h>
#include <wormedit/core/async_job.h>
#include <wormedit/core/document.h>
#include <wormedit/core/job_progress.h>
#include <wormedit/core/proposal.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/workspace.h>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>

namespace wormedit::sys {
// Shared by the rendered-audio exports (this preview clip and the whole chart in
// chart_audio_export.h): captured identity, prepared payload, output rules, publication.
struct audio_export_identity_t {
    document_stamp_t document;
    chart_id_t chart;
    auto operator==(const audio_export_identity_t&) const -> bool = default;
};
struct prepared_audio_export_t {
    std::shared_ptr<prepared_atomic_file_t> file;
    std::filesystem::path destination;
    bool replace_existing{};
};
using audio_export_completion_t = async_job_completion_outcome_t<audio_export_identity_t, prepared_audio_export_t>;

// The output file an export request names.
struct audio_export_destination_request_t {
    const song_document_t& document;
    const std::filesystem::path& asset_base;
    const std::string& filename;
    // Required extension, lowercase with the dot; appended when the filename has none.
    std::string_view extension;
    bool replace_existing{};
};
// Resolves the filename against the project folder and refuses project assets and,
// unless replacement is allowed, existing files.
[[nodiscard]] auto prepare_audio_export_destination(const audio_export_destination_request_t& request)
    -> result_t<std::filesystem::path, error_t<failure_code_t>>;

// Checks that the chart's export cuts can be applied to rendered audio.
[[nodiscard]] auto validate_export_cut_audio(const song_document_t& document, chart_id_t chart,
    const std::filesystem::path& asset_base, std::stop_token stop) -> result_t<void, error_t<failure_code_t>>;

// Publishes a completed export on the UI thread and posts one notification.
// `noun` names the export in messages ("Preview audio", "Chart audio").
[[nodiscard]] auto publish_audio_export(const audio_export_completion_t& completed, bool cancelled,
    const document_history_t& history, const workspace_controller_t& workspace,
    notification_sink_t& notifications, std::string_view noun) -> std::string;

// Where a chart's sounds come from on disk.
struct chart_audio_sources_t {
    std::filesystem::path asset_base, skin_directory, bundle_directory;
};

struct preview_audio_export_request_t {
    song_document_t document;
    ui::preview_audio_export_action_t settings;
    std::filesystem::path asset_base, skin_directory, bundle_directory;
    std::shared_ptr<job_progress_t> progress;
};
using preview_audio_export_job_t = async_job_t<preview_audio_export_request_t,
    prepared_audio_export_t, audio_export_identity_t>;
[[nodiscard]] auto prepare_preview_audio_export(const preview_audio_export_request_t&, std::stop_token)
    -> preview_audio_export_job_t::work_outcome_t;

namespace runtime {
class preview_audio_export_t {
  public:
    explicit preview_audio_export_t(task_scheduler_t& scheduler,
        notification_sink_t notifications = notification_sink_t::muted());
    [[nodiscard]] auto is_busy() const -> bool { return preview_audio_job_.is_busy(); }
    [[nodiscard]] auto start(const song_document_t& document,
        const ui::preview_audio_export_action_t& action, const std::filesystem::path& asset_base,
        const std::filesystem::path& skin, const std::filesystem::path& bundle) -> async_job_start_outcome_t;
    [[nodiscard]] auto poll(const document_history_t&, const workspace_controller_t&) -> std::optional<std::string>;
    [[nodiscard]] auto view() const -> ui::file_job_view_t;
    void cancel();
  private:
    notification_sink_t notifications_;
    preview_audio_export_job_t preview_audio_job_;
    std::shared_ptr<job_progress_t> preview_audio_progress_;
    bool preview_audio_cancelling_{};
};
}
}
