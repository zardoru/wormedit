#pragma once

#include <wormedit/core/document_command_types.h>
#include <wormedit/core/id.h>

#include <cstdint>
#include <optional>

namespace wormedit {
struct command_registry_t;
class notification_sink_t;
template <class Payload, class Stamp> struct proposal_t;
struct tap_timing_apply_proposal_t;
namespace audio { class preview_session_t; }
namespace ui {
struct tap_timing_action_t;
struct tap_timing_view_t;
}

namespace sys {
enum class application_command_kind_t;
class tap_clock_t;
class tap_timing_runtime_t;
struct tap_timing_assist_publication_t;

auto dispatch_tap_panel_action(tap_timing_runtime_t&, const ui::tap_timing_action_t&, document_history_t&,
                               tap_clock_t&, bool timing_locked, notification_sink_t&)
    -> std::optional<document_command_result_t>;
void build_tap_timing_view(tap_timing_runtime_t&, const song_document_t&, tap_clock_t&,
                           command_registry_t&, ui::tap_timing_view_t&, asset_id_t selected_music);
[[nodiscard]] auto prepare_tap_proposal(tap_timing_runtime_t&, tap_clock_t&, const song_document_t&,
                                        bool timing_locked)
    -> const std::optional<proposal_t<tap_timing_apply_proposal_t, chart_stamp_t>>&;
[[nodiscard]] auto invoke_tap_command(application_command_kind_t, tap_timing_runtime_t&, tap_clock_t&,
                                      std::optional<std::uint64_t> event_ns, notification_sink_t&) -> bool;

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
void publish_tap_assist_grid(const tap_timing_runtime_t&, audio::preview_session_t&,
                             std::optional<tap_timing_assist_publication_t>& published);
#endif

} // namespace sys
} // namespace wormedit
