#pragma once

#include "sys/audio/rendered_audio_export.h"

namespace wormedit::sys {
[[nodiscard]] auto prepare_preview_audio_export(const preview_audio_export_request_t&, std::stop_token)
    -> rendered_audio_export_outcome_t;
}
