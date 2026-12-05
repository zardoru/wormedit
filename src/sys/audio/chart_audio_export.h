#pragma once

#include "sys/audio/rendered_audio_export.h"

namespace wormedit::sys {
// Renders the whole chart as autoplay from its start until the last sound ends, applies
// export cuts, and streams the result through the chosen encoder into a temporary file
// beside the destination. Nothing is published here.
[[nodiscard]] auto prepare_chart_audio_export(const chart_audio_export_request_t&, std::stop_token)
    -> rendered_audio_export_outcome_t;
}
