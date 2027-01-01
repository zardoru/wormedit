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
#include <variant>

namespace wormedit::sys {
// Both render modes capture the same identity and publish through the same boundary.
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
[[nodiscard]] auto publish_audio_export(const audio_export_completion_t& completed,
    const document_history_t& history, const workspace_controller_t& workspace,
    notification_sink_t& notifications, std::string_view noun) -> std::string;

// Where a chart's sounds come from on disk.
struct chart_audio_sources_t {
    std::filesystem::path asset_base, skin_directory, bundle_directory;
};

template <class Settings>
struct rendered_audio_request_t {
    song_document_t document;
    Settings settings;
    chart_audio_sources_t sources;
    std::shared_ptr<job_progress_t> progress;
};

using rendered_audio_export_outcome_t = result_t<prepared_audio_export_t, error_t<failure_code_t>>;
using preview_audio_export_request_t = rendered_audio_request_t<ui::preview_audio_export_action_t>;
using chart_audio_export_request_t = rendered_audio_request_t<ui::chart_audio_export_action_t>;

namespace runtime {
class rendered_audio_export_t {
  public:
    using action_t = std::variant<ui::preview_audio_export_action_t, ui::chart_audio_export_action_t>;

    explicit rendered_audio_export_t(task_scheduler_t& scheduler,
        notification_sink_t notifications = notification_sink_t::muted());
    [[nodiscard]] auto is_busy() const -> bool { return job_.is_busy(); }
    [[nodiscard]] auto start(const song_document_t&, const action_t&, const chart_audio_sources_t&)
        -> async_job_start_outcome_t;
    void dispatch(const ui::audio_export_request_t&, const song_document_t&,
                  const std::filesystem::path& asset_base, const std::string& skin_directory,
                  bool file_job_busy);
    [[nodiscard]] auto poll(const document_history_t&, const workspace_controller_t&) -> std::optional<std::string>;
    [[nodiscard]] auto view() const -> ui::file_job_view_t;
    [[nodiscard]] auto codecs() const -> const ui::chart_audio_codecs_view_t& { return codecs_; }
    void cancel();

  private:
    void dispatch_export(const action_t&, const song_document_t&, const std::filesystem::path& asset_base,
                         const std::string& skin_directory, bool file_job_busy);

    using request_t = std::variant<preview_audio_export_request_t, chart_audio_export_request_t>;
    [[nodiscard]] static auto prepare(const request_t&, std::stop_token) -> rendered_audio_export_outcome_t;

    struct presentation_t {
        std::string_view noun;
        std::string_view blocked;
        std::string_view started;
        std::string_view preparing;
        std::string_view processing;
        std::string_view verifying;
        [[nodiscard]] auto label(job_phase_t phase) const -> std::string_view;
        [[nodiscard]] static auto from(const action_t&) -> const presentation_t&;
    };

    notification_sink_t notifications_;
    async_job_t<request_t, prepared_audio_export_t, audio_export_identity_t> job_;
    std::shared_ptr<job_progress_t> progress_;
    ui::chart_audio_codecs_view_t codecs_;
    const presentation_t* presentation_{};
};
} // namespace runtime
} // namespace wormedit::sys
