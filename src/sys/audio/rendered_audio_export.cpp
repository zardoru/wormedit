#include "sys/audio/rendered_audio_export.h"

#include <SDL3/SDL_filesystem.h>

namespace wormedit::sys::runtime {

void rendered_audio_export_t::dispatch(const ui::audio_export_request_t& action, const song_document_t& document,
                                       const std::filesystem::path& asset_base,
                                       const std::string& skin_directory, bool file_job_busy) {
    if (action.preview) dispatch_export(*action.preview, document, asset_base, skin_directory, file_job_busy);
    if (action.chart) dispatch_export(*action.chart, document, asset_base, skin_directory, file_job_busy);
}

void rendered_audio_export_t::dispatch_export(const action_t& action, const song_document_t& document,
    const std::filesystem::path& asset_base, const std::string& skin_directory, bool file_job_busy) {
    if (file_job_busy || is_busy()) {
        notifications_.post(notification_severity_t::warning, notification_source_t::export_,
                            "Wait for the current import or export to finish.");
        return;
    }
    const auto* base = SDL_GetBasePath();
    const auto started = start(document, action,
        {.asset_base = asset_base,
         .skin_directory = skin_directory,
         .bundle_directory = std::filesystem::path{base ? base : ""} / "assets/hitsounds"});
    if (!started)
        notifications_.post(notification_severity_t::warning, notification_source_t::export_,
                            started.error().message);
}

} // namespace wormedit::sys::runtime
