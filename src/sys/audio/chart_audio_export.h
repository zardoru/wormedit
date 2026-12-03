#pragma once
#include "sys/audio/preview_audio_export.h"
#include "ui/frontend/preview_audio.h"
#include "ui/frontend/file_jobs.h"
#include <wormedit/core/job_progress.h>

namespace wormedit::sys {
struct chart_audio_export_request_t {
    song_document_t document;
    ui::chart_audio_export_action_t settings;
    chart_audio_sources_t sources;
    std::shared_ptr<job_progress_t> progress;
};
using chart_audio_export_job_t = async_job_t<chart_audio_export_request_t,
    prepared_audio_export_t, audio_export_identity_t>;
// Renders the whole chart as autoplay from its start until the last sound ends, applies
// export cuts, and streams the result through the chosen encoder into a temporary file
// beside the destination. Nothing is published here.
[[nodiscard]] auto prepare_chart_audio_export(const chart_audio_export_request_t&, std::stop_token)
    -> chart_audio_export_job_t::work_outcome_t;
// The encoders this build can write.
[[nodiscard]] auto make_chart_audio_codecs_view() -> ui::chart_audio_codecs_view_t;

namespace runtime {
class chart_audio_export_t {
  public:
    explicit chart_audio_export_t(task_scheduler_t& scheduler,
        notification_sink_t notifications = notification_sink_t::muted());
    [[nodiscard]] auto is_busy() const -> bool { return job_.is_busy(); }
    [[nodiscard]] auto start(const song_document_t& document,
        const ui::chart_audio_export_action_t& action, const chart_audio_sources_t& sources)
        -> async_job_start_outcome_t;
    [[nodiscard]] auto poll(const document_history_t&, const workspace_controller_t&) -> std::optional<std::string>;
    [[nodiscard]] auto view() const -> ui::file_job_view_t;
    [[nodiscard]] auto codecs() const -> const ui::chart_audio_codecs_view_t& { return codecs_; }
    void cancel();
  private:
    notification_sink_t notifications_;
    chart_audio_export_job_t job_;
    std::shared_ptr<job_progress_t> progress_;
    ui::chart_audio_codecs_view_t codecs_;
    bool cancelling_{};
};
}
}
