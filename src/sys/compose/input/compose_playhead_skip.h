#pragma once

#include "sys/compose/actions/compose_action_outcome.h"

#include <chrono>
#include <cstdint>
#include <optional>

namespace wormedit {
struct chart_document_t;
struct document_history_t;
struct editor_interaction_state_t;
class export_cut_axis_t;
struct measure_index_t;
struct timing_index_t;

namespace sys {
struct application_command_state_t;

enum class playhead_skip_unit_t { snap, beat, measure, page, rows };

// Target row of a playhead skip while playing. One snap goes to the next or previous active-snap
// row strictly past the playhead; one beat uses quarter-note boundaries independently of snap.
// Fractional boundaries round to an integer row, with at least one row of progress. One measure keeps the playhead's offset in the neighboring
// measure, clamped to that measure's length; rows moves by a rounded row count.
// Page uses measure stepping with a two-beat minimum per measure requested. `amount` is
// signed (negative goes back) and the result is clamped to the chart's rows.
// With a cut axis the result never lands in a hidden row: beat and snap steps count only visible
// steps, and any landing inside a cut moves to the nearest visible row in the travel direction,
// like the parked edit cursor. With `timing`, a kept row whose own time falls inside the cut is
// skipped too: a playing seek there collapses onto the seam and reads back past the cut, so the
// playhead would never get back before it.
[[nodiscard]] auto playhead_skip_target_row(const measure_index_t& measures, double playhead_row,
                                            playhead_skip_unit_t unit, double amount,
                                            std::uint64_t divisions_per_measure,
                                            std::uint64_t snap_denominator,
                                            const export_cut_axis_t* cut_axis = nullptr,
                                            const timing_index_t* timing = nullptr)
    -> std::optional<std::uint64_t>;

// Moves the playing preview to the skip target with a single seek. Playback continues from the
// new point. A failed seek keeps playing from the prior position and reports the seek message.
[[nodiscard]] auto skip_playing_playhead(const document_history_t& history,
                                         application_command_state_t& application,
                                         const chart_document_t& chart,
                                         std::uint64_t snap_denominator, playhead_skip_unit_t unit,
                                         double amount, const export_cut_axis_t* cut_axis = nullptr,
                                         const timing_index_t* timing = nullptr)
    -> compose_action_outcome_t;

// Continuous viewport motion uses displayed pixels, retaining fractional rows through
// the audio-frame conversion instead of taking one beat step per input frame. The scroll holds
// the record (see hold_scrolled_playhead): each step continues from the held row.
[[nodiscard]] auto scroll_playing_playhead(const document_history_t& history,
    application_command_state_t& application, const chart_document_t& chart,
    const editor_interaction_state_t& state, double delta_pixels) -> compose_action_outcome_t;

// A scroll gesture ends once no scroll has arrived for this long and scrub audio is not holding.
inline constexpr auto playhead_hold_idle_window = std::chrono::milliseconds{100};

struct playhead_hold_input_t {
    // Scrub audio still holds playback: the gesture moves, rests, or waits to resume.
    bool scrub_holding{};
    // The muted preview reached its end by itself, not through Stop, a failure or a rebind.
    bool preview_ran_out{};
};

// Scrolling a playing chart holds the record like a hand on a turntable. Call once per frame
// after the audio clock is read. While the gesture lasts (`scrub_holding`, or a scroll within
// playhead_hold_idle_window) the playhead is the scrolled row, not the muted audio clock that
// runs on between seeks. When it ends, one seek resumes playback from the held row, unmuted
// inside the seek, and the hold clears. A preview that ran out under the hold starts again at the
// held row: muted while the gesture lasts, audible once it has ended. The outcome of a seek or
// start is returned, keeping a transport rejection, which also ends the hold. Leaving the chart,
// stopping, or any other seek drops the hold.
[[nodiscard]] auto hold_scrolled_playhead(const document_history_t& history,
    application_command_state_t& application, const chart_document_t* chart,
    const playhead_hold_input_t& input) -> std::optional<compose_action_outcome_t>;


} // namespace sys
} // namespace wormedit
