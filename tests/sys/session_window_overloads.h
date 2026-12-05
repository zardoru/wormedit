#pragma once

// Test-only adapters: tests build the whole workspace_action_t, while the transport and
// menu-command checks take only the requests they read.
#include "sys/app/application_command_state.h"
#include "sys/app/transport_commands.h"
#include "sys/audio/transport_player_actions.h"
#include "sys/commands/application_command_dispatch.h"
#include "ui/frontend/actions.h"

#include <functional>
#include <optional>

namespace wormedit::sys {

// A device-free transport for command and frontend routing tests.
struct test_transport_t final : transport_commands_t {
    explicit test_transport_t(application_command_state_t& state, bool initially_playing = false)
        : playing(initially_playing), state_(state) { state_.bind_transport(this); }

    ~test_transport_t() override {
        if (&state_.transport() == this) state_.bind_transport(nullptr);
    }
    test_transport_t(const test_transport_t&) = delete;
    auto operator=(const test_transport_t&) -> test_transport_t& = delete;

    bool playing;
    std::function<bool()> read_playing;
    std::function<bool()> paused;
    std::function<std::string()> play;
    std::function<void()> hard_stop;
    std::function<void()> restore;
    std::function<compose_action_outcome_t(std::uint64_t)> seek_frame;
    std::function<compose_action_outcome_t(std::int64_t)> seek_time;
    std::function<compose_action_outcome_t(std::uint64_t)> play_at_frame;
    std::function<void(std::optional<bool>)> mute_next_restart;
    std::function<bool(rational_t)> change_rate;
    std::function<bool(bool)> change_keep_pitch;
    std::function<bool(chart_id_t, std::span<const std::uint64_t>)> change_bgm_mix;
    std::function<bool(chart_id_t, std::span<const layer_id_t>)> change_layer_assist;
    std::function<bool(chart_id_t, std::uint64_t, std::uint64_t, std::uint64_t, bool)> change_loop;
    bool loop_enabled{};

    auto is_active() const -> bool override { return is_inline_active(); }
    auto is_preview_playing() const -> bool override { return read_playing ? read_playing() : playing; }
    auto is_preview_paused() const -> bool override { return paused && paused(); }
    auto play_pause() -> std::string override { return play ? play() : std::string{}; }
    void stop() override { if (hard_stop) hard_stop(); }
    void cancel_restore() override { if (restore) restore(); }
    auto seek(std::uint64_t frame) -> compose_action_outcome_t override {
        return seek_frame ? seek_frame(frame) : transport_commands_t::seek(frame);
    }
    auto play_at_source_frame(std::uint64_t frame) -> compose_action_outcome_t override {
        return play_at_frame ? play_at_frame(frame) : transport_commands_t::play_at_source_frame(frame);
    }
    void mute_at_next_restart(std::optional<bool> muted) override {
        if (mute_next_restart) mute_next_restart(muted);
    }
    auto seek_audio_milliseconds(std::int64_t milliseconds) -> compose_action_outcome_t override {
        return seek_time ? seek_time(milliseconds) : transport_commands_t::seek_audio_milliseconds(milliseconds);
    }
    auto set_playback_rate(rational_t rate) -> bool override { return change_rate && change_rate(rate); }
    auto set_keep_pitch(bool enabled) -> bool override { return change_keep_pitch && change_keep_pitch(enabled); }
    auto set_bgm_mix(chart_id_t chart, std::span<const std::uint64_t> muted) -> bool override {
        return change_bgm_mix && change_bgm_mix(chart, muted);
    }
    auto set_layer_assist(chart_id_t chart, std::span<const layer_id_t> layers) -> bool override {
        return change_layer_assist && change_layer_assist(chart, layers);
    }
    auto has_loop_selection() const -> bool override { return loop_enabled; }
    auto set_loop_selection(chart_id_t chart, std::uint64_t revision, std::uint64_t begin,
                            std::uint64_t end, bool enabled) -> bool override {
        return change_loop && change_loop(chart, revision, begin, end, enabled);
    }

private:
    application_command_state_t& state_;
};

[[nodiscard]] inline auto dispatch_transport_player_action(
    const wormedit::ui::workspace_action_t& action, application_command_state_t& application_state,
    notification_sink_t notifications = notification_sink_t::muted()) -> std::optional<std::string> {
    return dispatch_transport_player_action(action.kind, action.transport, action.player_preview_settings,
                                            application_state, notifications);
}

inline auto compose_menu_command_is_current(const wormedit::ui::workspace_action_t& action,
    const document_history_t& history, const workspace_controller_t& workspace) -> bool {
    return compose_menu_command_is_current(action.compose, action.input.shortcuts, action.stamp, history,
                                           workspace);
}


} // namespace wormedit::sys
