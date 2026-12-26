#pragma once
#include <wormedit/core/diagnostic.h>
#include <wormedit/core/id.h>
#include <wormedit/core/measure.h>
#include <wormedit/core/vocabulary.h>

#include <cstddef>
#include <span>
#include <vector>

namespace wormedit {
struct chart_document_t;

inline constexpr std::size_t maximum_timing_passage_lines = 32'768;

// One measure at one BPM, like an osu! red line and the time up to the next one.
struct timing_passage_line_t {
    rational_t milliseconds;
    rational_t beats_per_minute;
    auto operator==(const timing_passage_line_t&) const -> bool = default;
};

// Lines that follow one another from a time in the song's audio.
struct timing_passage_t {
    signed_rational_t begin_milliseconds;
    std::vector<timing_passage_line_t> lines;
    auto operator==(const timing_passage_t&) const -> bool = default;
};

// Replaces the chart's BPMs and bar lines during each passage. Everything else keeps its audio
// time, and the chart's own BPM and beat resume where the passage ends. The chart gets a finer grid
// when the lines need one to keep their BPM. `first_id` is the first free ID for the new BPM events.
// Diagnostics reject the edit; run it on a transaction's working copy.
[[nodiscard]] auto write_timing_passages(chart_document_t& chart, std::span<const timing_passage_t> passages,
                                         object_id_t first_id) -> diagnostic_list_t;
} // namespace wormedit
