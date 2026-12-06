#include "ui/nuklear/audio/audio_ui_window.h"

#include "ui/frontend/compose_request.h"

namespace wormedit::ui {

void audio_ui_window_t::request_sound_audition(resource_id_t resource, const request_stamp_t& target) {
    if (compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
    compose.kind = WORM_UI_COMPOSE_ACTION_AUDITION_SOUND;
    compose.resource.id = resource;
    stamp.project_id = target.project_id;
    stamp.chart_id = target.chart_id;
    stamp.document_revision = target.document_revision;
}

void audio_ui_window_t::request_sound_source_copy(asset_id_t asset, chart_id_t chart, std::uint64_t revision) {
    if (compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
    compose.resource.asset_id = asset;
    stamp.chart_id = chart;
    stamp.document_revision = revision;
    compose.kind = WORM_UI_COMPOSE_ACTION_COPY_RESOURCE_TO_PROJECT;
}

} // namespace wormedit::ui
