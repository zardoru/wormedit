#include "ui/nuklear/audio/audio_playhead.h"

#include "ui/frontend/audio_slices_view.h"

#include <utility>

namespace wormedit::ui {

void audio_playhead_t::follow(asset_id_t sound, const audio_playhead_view_t* playing) {
    if (sound != sound_) {
        *this = {};
        sound_ = sound;
    }
    if (!playing) {
        if (playing_from_ && !is_settled_) frame_ = origin_;
        playing_from_.reset();
        return;
    }
    if (playing_from_ != playing->begin_frame) {
        playing_from_ = playing->begin_frame;
        if (std::exchange(resumed_at_, std::nullopt) != playing->begin_frame) origin_ = playing->begin_frame;
        is_settled_ = false;
    }
    if (!is_settled_) frame_ = playing->frame;
}

void audio_playhead_t::place(std::uint64_t frame) {
    frame_ = origin_ = frame;
    resumed_at_.reset();
    is_settled_ = true;
}

auto audio_playhead_t::resume() -> std::uint64_t {
    resumed_at_ = frame_;
    return frame_;
}

} // namespace wormedit::ui
