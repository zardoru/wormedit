#pragma once

#include <wormedit/core/catalogs.h>

namespace wormedit {

inline constexpr std::size_t editor_selection_object_kind_count = static_cast<std::size_t>(editor_selection_object_kind_t::bar_line) + 1;
struct timing_lane_descriptor_t {
    timing_lane_kind_t kind;
    std::string_view short_label;
    std::string_view label;
    editor_selection_object_kind_t selection_kind;
};
// A row supplies both menu labels and both directions of selection lookup.
// These events apply across the chart. A per-column property needs its own
// lane identity and save format before adding a row here.
// Keep rows in timing_lane_kind_t order. Run scripts/check-edits after editing.
inline constexpr std::array timing_lanes{
    timing_lane_descriptor_t{timing_lane_kind_t::bpm, "BPM", "BPM · tempo", editor_selection_object_kind_t::bpm_event},
    timing_lane_descriptor_t{timing_lane_kind_t::scroll, "SV", "SV · scroll multiplier", editor_selection_object_kind_t::scroll_event},
    timing_lane_descriptor_t{timing_lane_kind_t::speed, "SPD", "SPEEDS · speed transitions", editor_selection_object_kind_t::speed_event},
    timing_lane_descriptor_t{timing_lane_kind_t::stop, "STP", "Stop · pause after notes", editor_selection_object_kind_t::stop_event},
    timing_lane_descriptor_t{timing_lane_kind_t::delay, "DLY", "Delay · pause before notes", editor_selection_object_kind_t::delay_event},
    timing_lane_descriptor_t{timing_lane_kind_t::warp, "WRP", "Warp · skip chart rows", editor_selection_object_kind_t::warp_event},
    timing_lane_descriptor_t{timing_lane_kind_t::kiai, "KIA", "Kiai · highlight sections", editor_selection_object_kind_t::kiai_event},
    timing_lane_descriptor_t{timing_lane_kind_t::anchor, "ANC", "Anchor · timing references", editor_selection_object_kind_t::timing_anchor},
    timing_lane_descriptor_t{timing_lane_kind_t::volume, "VOL", "Volume · osu! hitsound volume", editor_selection_object_kind_t::volume_event},
    timing_lane_descriptor_t{timing_lane_kind_t::sample_set, "SET", "Sample set · osu! timing samples", editor_selection_object_kind_t::sample_set_event},
};
static_assert(is_catalog_exhaustive(timing_lanes, timing_lane_kind_count),
              "Give each timing lane one row in timing_lane_kind_t order.");

constexpr auto timing_lane_for_selection(editor_selection_object_kind_t kind)
    -> std::optional<timing_lane_kind_t> {
    for (const auto& lane : timing_lanes)
        if (lane.selection_kind == kind) return lane.kind;
    return std::nullopt;
}

constexpr auto selection_kind_for_timing_lane(timing_lane_kind_t kind)
    -> std::optional<editor_selection_object_kind_t> {
    const auto* lane = find_catalog_entry(timing_lanes, kind);
    if (!lane) return std::nullopt;
    return lane->selection_kind;
}

// Every selection kind belongs to exactly one lane or is explicitly unrelated.
static_assert([] {
    using enum editor_selection_object_kind_t;
    std::array<unsigned, editor_selection_object_kind_count> uses{};
    for (auto kind : {note, bgm_event, bga_event, bookmark, section, bar_line})
        ++uses[static_cast<std::size_t>(kind)];
    for (const auto& lane : timing_lanes)
        ++uses[static_cast<std::size_t>(lane.selection_kind)];
    for (auto count : uses)
        if (count != 1) return false;
    return true;
}(), "Give each timing lane its own selection kind. List other selections separately.");

} // namespace wormedit
