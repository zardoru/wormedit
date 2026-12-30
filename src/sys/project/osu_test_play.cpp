#include "sys/project/osu_test_play.h"

#include <string_view>
#include <utility>

namespace wormedit::sys {
namespace {
#ifdef __EMSCRIPTEN__
constexpr std::string_view opened_message = "Beatmap downloaded. Open it with osu! to import it.";
#else
constexpr std::string_view opened_message = "Beatmap sent to osu!. Its import notification opens the map.";
#endif
} // namespace

runtime::osu_test_play_t::osu_test_play_t(task_scheduler_t& scheduler, notification_sink_t notifications,
                                          open_function_t open)
    : notifications_(std::move(notifications)), open_(std::move(open)),
      job_(scheduler, 1, "Open in osu! could not start.", "A chart is already being prepared for osu!.",
           "Open in osu! returned no beatmap.", async_job_destruction_policy_t::release) {}

auto runtime::osu_test_play_t::build(const osu_test_archive_request_t& request, std::stop_token stop)
    -> job_t::work_outcome_t {
    auto archive = osu_test_archive_t::from(request, stop);
    if (archive) return std::move(*archive);
    return std::unexpected(error_t<failure_code_t>{
        stop.stop_requested() ? failure_code_t::cancelled : failure_code_t::task_failed, std::move(archive.error())});
}

auto runtime::osu_test_play_t::start(const song_document_t& document, std::optional<chart_id_t> chart,
                                     const std::filesystem::path& asset_base, std::string osu_path) -> bool {
    const auto refuse = [&](std::string_view message) {
        notifications_.post(notification_severity_t::warning, notification_source_t::export_, message);
        return false;
    };
    if (!chart || !document.read_chart(*chart)) return refuse("Select a chart to open in osu!.");
    if (asset_base.empty()) return refuse("Save the project before opening it in osu! (Ctrl+S).");
    // A chart on its way is opened as it is; a second request must not drop it.
    if (is_busy()) return refuse("A chart is already being prepared for osu!.");
    auto progress = std::make_shared<job_progress_t>();
    const auto started = job_.request(
        [&] {
            return osu_test_archive_request_t{
                .document = document, .chart = *chart, .asset_base = asset_base, .progress = progress};
        },
        document_stamp_t::from(document), build);
    if (!started) return refuse(started.error().message);
    progress_ = std::move(progress);
    osu_path_ = std::move(osu_path);
    return true;
}

auto runtime::osu_test_play_t::poll() -> bool {
    const auto completed = job_.poll();
    if (!completed) return true;
    progress_.reset();
    if (!*completed) {
        const auto& cause = completed->error().cause;
        notifications_.post(cause.code == failure_code_t::cancelled ? notification_severity_t::info
                                                                    : notification_severity_t::error,
                            notification_source_t::export_, cause.message);
        return true;
    }
    const auto& archive = *completed->value().payload;
    if (const auto opened = open_(archive.path, osu_path_); !opened) {
        notifications_.post({.severity = notification_severity_t::error,
                             .source = notification_source_t::export_,
                             .message = "Could not open osu!. Set its path in Options → External players.",
                             .detail = opened.error()});
        return false;
    }
    notifications_.post({.severity = archive.losses.empty() ? notification_severity_t::success
                                                            : notification_severity_t::warning,
                         .source = notification_source_t::export_,
                         .message = std::string{opened_message} +
                                    (archive.losses.empty() ? "" : " The conversion had losses."),
                         .detail = archive.losses});
    return true;
}

void runtime::osu_test_play_t::cancel() { job_.cancel(async_job_cancel_policy_t::retain_completion); }

auto runtime::osu_test_play_t::view() const -> ui::file_job_view_t {
    if (!progress_) return {};
    return {.active = is_busy(),
            .cancelling = job_.is_cancel_requested(),
            .completed = progress_->completed.load(),
            .total = progress_->total.load(),
            .label = "Preparing the beatmap for osu!"};
}

} // namespace wormedit::sys
