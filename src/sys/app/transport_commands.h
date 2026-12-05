#pragma once

#include "sys/compose/actions/compose_action_outcome.h"

#include <wormedit/core/id.h>
#include <wormedit/core/measure.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace wormedit {
struct preview_mix_t;

namespace sys {

// Command-facing transport. Inert defaults serve builds without audio and let
// a focused test fake implement only the operations it exercises.
class transport_commands_t {
public:
    virtual ~transport_commands_t() = default;
    virtual auto is_active() const -> bool = 0;
    virtual auto is_preview_playing() const -> bool { return false; }
    virtual auto is_preview_paused() const -> bool { return false; }
    auto is_inline_active() const -> bool { return is_preview_playing() || is_preview_paused(); }
    virtual auto preview_end_frame() const -> std::optional<std::uint64_t> { return std::nullopt; }
    virtual auto preview_frame_from_source(std::uint64_t frame) const -> std::uint64_t {
        return frame;
    }
    virtual auto play_pause() -> std::string { return {}; }
    virtual auto play_from_start() -> std::string { return {}; }
    virtual void stop() {}
    virtual void cancel_restore() {}
    virtual auto seek(std::uint64_t) -> compose_action_outcome_t {
        return compose_action_outcome_t::blocked(
            "Chart preview seek is unavailable.", notification_source_t::input);
    }
    // Starts the stopped chart preview at an exact source frame (a chart position's own time).
    virtual auto play_at_source_frame(std::uint64_t) -> compose_action_outcome_t {
        return compose_action_outcome_t::blocked(
            "Chart preview is unavailable.", notification_source_t::audio);
    }
    // The mute the next preview start or seek applies while the device is paused; empty withdraws.
    virtual void mute_at_next_restart(std::optional<bool>) {}
    virtual auto audio_milliseconds() const -> std::optional<std::int64_t> { return std::nullopt; }
    virtual auto seek_audio_milliseconds(std::int64_t) -> compose_action_outcome_t {
        return compose_action_outcome_t::blocked(
            "Audio-time bookmark seek is unavailable.", notification_source_t::input);
    }
    virtual auto has_loop_selection() const -> bool { return false; }
    virtual auto set_loop_selection(chart_id_t, std::uint64_t, std::uint64_t, std::uint64_t, bool)
        -> bool { return false; }
    virtual auto set_playback_rate(rational_t) -> bool { return false; }
    virtual auto set_keep_pitch(bool) -> bool { return false; }
    virtual auto set_layer_assist(chart_id_t, std::span<const layer_id_t>) -> bool { return false; }
    virtual auto set_bgm_mix(chart_id_t, std::span<const std::uint64_t>) -> bool { return false; }
    virtual auto set_preview_mix(const preview_mix_t&) -> bool { return false; }
};

} // namespace sys
} // namespace wormedit
