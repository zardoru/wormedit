#pragma once
// How fine a chart's grid must be so that sections of a given length in time keep their BPM in
// whole rows: 1 ms at 140 BPM is half a row of the usual grid.
#include <wormedit/core/measure.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

namespace wormedit::timing_grid {

inline constexpr auto finest_divisions = default_divisions_per_standard_measure * 100'000;
// How far a section's BPM may drift before the chart needs a finer grid, and on a finer grid.
inline constexpr auto bpm_tolerance = 0.01L;
inline constexpr auto finer_bpm_tolerance = 0.001L;

inline auto rows_in_beats(long double beats, std::uint64_t divisions) -> long double {
    return beats * static_cast<long double>(divisions) / 4.0L;
}

inline auto whole_rows(long double rows) -> long double { return std::max(1.0L, std::round(rows)); }

inline auto keeps_bpms(std::span<const long double> section_beats, std::uint64_t divisions, long double tolerance)
    -> bool {
    return std::ranges::all_of(section_beats, [&](long double beats) {
        const auto rows = rows_in_beats(beats, divisions);
        return std::fabs(whole_rows(rows) - rows) <= rows * tolerance;
    });
}

// `divisions`, or the coarsest power of ten times it that keeps the BPM of every section. Sections
// that nearly stop time can need more than the finest grid; those end up a little too fast.
inline auto divisions_keeping_bpms(std::span<const long double> section_beats, std::uint64_t divisions)
    -> std::uint64_t {
    if (keeps_bpms(section_beats, divisions, bpm_tolerance)) return divisions;
    while (divisions <= finest_divisions / 10) {
        divisions *= 10;
        if (keeps_bpms(section_beats, divisions, finer_bpm_tolerance)) break;
    }
    return divisions;
}

} // namespace wormedit::timing_grid
