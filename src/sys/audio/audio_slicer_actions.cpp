#include "sys/audio/audio_slicer_runtime.h"
#include "sys/audio/sound_cut_actions.h"
#include "sys/compose/actions/compose_audition_requests.h"

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include "sys/audio/sdl_audition_output.h"
#endif

namespace wormedit::sys::runtime {

void audio_slicer_t::dispatch(const ui::audio_slicer_action_t& action, document_history_t& history,
                              workspace_controller_t& workspace, compose_auditions_t& auditions,
                              [[maybe_unused]] sdl_audition_output_t* output) {
    if (const auto* draft = std::get_if<ui::audio_slicer_settings_t>(&action)) {
        revise_draft(*draft);
        return;
    }
    if (const auto* piece = std::get_if<ui::audio_slicer_audition_t>(&action)) {
        auditions.submit(catalog_audition_request_t{.resource = piece->resource,
            .frames = catalog_audition_request_t::frames_t{piece->begin_frame, piece->end_frame}});
        return;
    }
    if (std::holds_alternative<ui::audio_slicer_stop_t>(action)) {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        if (output) (void)output->stop();
#endif
        return;
    }
    if (const auto* cuts = std::get_if<ui::audio_cuts_edit_t>(&action)) {
        apply_sound_cut_edit(history, workspace, *cuts, notifications_);
        return;
    }
    if (const auto* midi = std::get_if<ui::audio_midi_open_t>(&action)) {
        open_midi(*midi);
        return;
    }
    if (const auto* midi = std::get_if<ui::audio_midi_save_t>(&action)) {
        save_midi(*midi);
        return;
    }
    if (const auto* recording = std::get_if<ui::audio_midi_recording_t>(&action)) {
        use_recording(*recording);
        return;
    }
    slice(history, workspace, std::get<ui::audio_slicer_plan_key_t>(action));
}

} // namespace wormedit::sys::runtime
