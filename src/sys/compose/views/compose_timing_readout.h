#pragma once

#include <wormedit/core/vocabulary.h>

#include <array>
#include <optional>

namespace wormedit { struct timing_index_t; }

namespace wormedit::sys {

struct recipe_areas_view_t;
struct speed_spans_view_t;
struct sv_steps_view_t;

// The timing lanes whose value stays in force between events, so it can be read at any row.
inline constexpr std::array timing_readout_lanes{
    timing_lane_kind_t::bpm, timing_lane_kind_t::scroll, timing_lane_kind_t::speed};

// What the BPM, SV and SPD lanes draw, asked for the value in force at one row.
struct timing_readout_source_t {
    const timing_index_t& timing;
    const sv_steps_view_t* scrolls{};
    const speed_spans_view_t* speeds{};
    const recipe_areas_view_t* recipes{};

    // `row` may lie between rows. Nothing when a recipe there cannot be evaluated.
    [[nodiscard]] auto value_at(timing_lane_kind_t lane, double row) const -> std::optional<double>;
};

} // namespace wormedit::sys
