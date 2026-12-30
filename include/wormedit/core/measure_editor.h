#pragma once

#include <wormedit/core/command.h>
#include <wormedit/core/vocabulary.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>
#include <vector>

namespace wormedit {

struct measure_edit_limits_t {
    std::size_t maximum_measures{1'000'000};
    std::uint64_t maximum_rows_per_measure{1'000'000'000};
};

struct insert_measure_action_t {
    chart_id_t chart;
    std::size_t before_index{};
    measure_definition_t definition{{1, 1}, meter_t{4, 4}};
};

struct update_measure_definition_action_t {
    chart_id_t chart;
    measure_id_t measure;
    measure_definition_t definition;
};

// Gives every listed measure the same definition in one undo step. Duplicate or
// unknown IDs, an empty list, or an invalid definition reject the whole edit.
struct update_measures_definition_action_t {
    chart_id_t chart;
    std::vector<measure_id_t> measures;
    measure_definition_t definition;
};

// Gives each listed measure (by position in the chart) the definition while every positioned object keeps its row counted from the start of the
// song: the bar line moves, and objects that were in a shortened measure (or after it) are
// re-bucketed into whichever measures now contain their rows. `measure_index` may name a virtual
// tail measure of a chart that has one; the measures up to it are created first. Measures are
// appended at the end when a shortened chart would otherwise cut objects off.
//
// With `propagate`, everything from the end of each resized measure on (bar lines, notes, BGM, BGA,
// timing and markers) moves by the change in length instead, so later content keeps its place in its
// own measure. Objects inside the resized measure keep their rows either way. The edit is rejected
// when shortening would overlap notes, or for charts a time shift cannot move.
struct resize_measure_keep_rows_action_t {
    chart_id_t chart;
    std::vector<std::size_t> measure_indices;
    measure_definition_t definition;
    // Ratio-only edits retain matching meter notation; incompatible meters clear.
    bool preserve_meter{};
    bar_line_time_t bar_line_time{bar_line_time_t::keep_song_time};
    [[nodiscard]] auto definition_for(const measure_definition_t& current) const -> measure_definition_t;
};

// Moves the bar line that ends `measure_index`: that measure takes `before` and the next one
// takes `after`, whose lengths must add up to what they had. No other bar line moves, and every
// object keeps its row from the start of the song. The next measure may be a virtual tail measure.
struct move_bar_line_action_t {
    chart_id_t chart;
    std::size_t measure_index{};
    measure_definition_t before;
    measure_definition_t after;
};

// Creates default measures at the end of a chart with a virtual tail until it has `count` of
// them, so an edit can name a measure that so far exists only on the virtual canvas.
struct materialize_measures_action_t {
    chart_id_t chart;
    std::size_t count{};
};

// Inserts a bar line without changing the chart duration or any absolute object row.
struct split_measure_action_t {
    chart_id_t chart;
    local_position_t position;
};

// Removes the bar line that starts `measure`, merging it into the measure before it; every object
// keeps its row (the inverse of a split). The first measure has no removable bar line.
struct remove_bar_line_action_t {
    chart_id_t chart;
    measure_id_t measure;
};

struct delete_measure_action_t {
    chart_id_t chart;
    measure_id_t measure;
};

// Removes a measure together with its contents: notes and BGM events that sit
// in it are deleted, holds ending inside it are shortened to its start, and
// every other positioned object inside it moves to the start of the following
// measure. Later content keeps its musical position.
struct remove_measure_with_contents_action_t {
    chart_id_t chart;
    measure_id_t measure;
};

// Replaces empty row travel with an exact beat-based pause, moving every later
// object and endpoint earlier. Stop removes (begin,end]; Delay removes
// [begin,end), matching the event's side of the pause. Optionally removes the
// same rows from measure geometry; otherwise existing measure heads stay put.
struct convert_range_to_pause_action_t {
    chart_id_t chart;
    position_span_t range;
    pause_kind_t kind{pause_kind_t::stop};
    bool resize_measures{};
};

using measure_edit_action_t =
    std::variant<convert_range_to_pause_action_t, insert_measure_action_t, update_measure_definition_action_t,
                 update_measures_definition_action_t,
                 resize_measure_keep_rows_action_t, move_bar_line_action_t, materialize_measures_action_t, split_measure_action_t, remove_bar_line_action_t, delete_measure_action_t, remove_measure_with_contents_action_t>;

struct measure_removal_proposal_t {
    std::size_t deleted_notes{};
    std::size_t deleted_bgm_events{};
    std::size_t deleted_bga_events{};
    // Holds from earlier measures whose end lay inside the removed measure.
    std::size_t shortened_holds{};
    // Timing, warp, marker, section, sound-channel and layout positions
    // that move to the start of the following measure.
    std::size_t moved_positions{};
    diagnostic_list_t diagnostics;

    [[nodiscard]] explicit operator bool() const noexcept {
        return diagnostics.empty();
    }
};

// Removes the bar line that starts each listed measure: it merges into the measure before it,
// and every object keeps its row from the start of the song (the inverse of a split). The chart's
// first measure has no removable bar line. Diagnostics reject the edit; run it on a transaction's
// working copy.
[[nodiscard]] auto remove_bar_lines(chart_document_t& chart, std::span<const measure_id_t> measures,
                                    measure_edit_limits_t limits = {}) -> diagnostic_list_t;

// Adds a bar line at each listed row counted from the start of the song, splitting the measure it
// lands in; every object keeps its row (the inverse of `remove_bar_lines`). A row that already
// starts a measure or ends the chart is a no-op; a row past the end rejects. Diagnostics reject the
// whole edit and leave the chart untouched.
[[nodiscard]] auto add_bar_lines(chart_document_t& chart, std::span<const std::uint64_t> rows,
                                 measure_edit_limits_t limits = {}) -> diagnostic_list_t;

// Moves the bar line that starts each listed measure, and the chart's end when `move_end` is set,
// by the same signed number of rows. Every object keeps its row from the start of the song; the
// measures around a moved bar line absorb the change, and a lane layout change starting at a bar
// line moves with it. Bar lines may not cross each other or the chart's start or end. Diagnostics
// reject the edit; run it on a transaction's working copy. Row moves that also carry objects go
// through `time_shift.h`, which uses this for the geometry.
[[nodiscard]] auto move_bar_lines(chart_document_t& chart, std::span<const measure_id_t> measures,
                                  std::int64_t rows, bool move_end = false,
                                  measure_edit_limits_t limits = {}) -> diagnostic_list_t;

// Counts what `remove_measure_with_contents_action_t` would do without
// mutating the chart; diagnostics explain why the removal would be rejected.
[[nodiscard]] auto propose_measure_removal(const chart_document_t& chart, measure_id_t measure)
    -> measure_removal_proposal_t;

// True when a timing event, layout segment, hold end, marker or other positioned object
// still names `measure`. Such a measure cannot be deleted as an empty one.
[[nodiscard]] auto has_measure_positioned_objects(const chart_document_t& chart,
                                                    measure_id_t measure) -> bool;

// Append default 4/4 measures through the source audio's end using the chart's
// final BPM and exact existing timing. Existing IDs and positions stay intact.
// Unknown stream lengths are a no-op; invalid or excessive extents fail before
// modifying the chart. Callers commit the resulting draft through history.
[[nodiscard]] auto extend_chart_to_audio_end(chart_document_t& chart,
                                             const audio_stream_info_t& stream,
                                             measure_edit_limits_t limits = {}) -> bool;

// The same for a chart that comes from a chart file, whose own measures stop near its last note.
// The added measures repeat its closing bar, so they bring no meter change to write back. A BMS
// chart, or one that cannot reach the end, stays as it is.
void extend_imported_chart_to_audio_end(chart_document_t& chart, const audio_stream_info_t& stream);

// Extend default measure storage through an object head at this absolute row.
[[nodiscard]] auto extend_chart_to_row(chart_document_t&, std::uint64_t row,
    measure_edit_limits_t limits = {}) -> bool;

// Extend every chart to the end of `stream`, or of the longest linked music/BGM source.
// BMS charts are left alone: their canvas already reaches the last addressable measure.
// False when a chart could not be extended; an edit rejects its whole draft then.
[[nodiscard]] auto extend_charts_to_audio_end(song_document_t& document,
                                              const audio_stream_info_t& stream) -> bool;
[[nodiscard]] auto extend_charts_to_audio_end(song_document_t& document) -> bool;

// Rebuilds only bar geometry as standard 4/4 measures while preserving every
// absolute object/timing row. The final empty tail pads to a complete bar.
// Failure leaves the input unchanged; use on a detached export draft.
[[nodiscard]] auto rebar_standard_measures(chart_document_t& chart,
    measure_edit_limits_t limits = {}) -> diagnostic_list_t;

// Applies one structural or definition edit through shared document history.
// Insertions preserve existing measure IDs and local positions. Deletion is
// deliberately conservative: any remaining object that names the measure makes
// the complete proposal invalid and leaves history untouched.
[[nodiscard]] auto apply_measure_edit(document_history_t& history,
                                      const measure_edit_action_t& action,
                                      measure_edit_limits_t limits = {})
    -> document_command_result_t;

} // namespace wormedit
