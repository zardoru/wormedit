#include "sv_recipe_baseline.h"
#include <wormedit/core/rational.h>

#include <algorithm>
#include <cstddef>
#include <iterator>

namespace wormedit {

using sv_recipe_detail::authored_multiplier_t;

namespace {

struct ordered_multiplier_t {
    std::uint64_t row{};
    std::size_t source_order{}, index_order{};
    long double value{};
    auto operator<=>(const ordered_multiplier_t&) const = default;
    auto operator==(const ordered_multiplier_t&) const -> bool = default;
};

// The values of timing events in playback order; the last on a row is the one that lasts.
template <typename Event>
auto ordered_values(const std::vector<Event>& events, signed_rational_t Event::* value,
                    const measure_index_t& index) -> std::vector<authored_multiplier_t> {
    std::vector<ordered_multiplier_t> ordered;
    ordered.reserve(events.size());
    for (std::size_t i = 0; i < events.size(); ++i)
        if (const auto row = index.row_of(events[i].position))
            ordered.emplace_back(*row, events[i].provenance.source_order, i, to_long_double(events[i].*value));
    std::ranges::sort(ordered);
    std::vector<authored_multiplier_t> result;
    result.reserve(ordered.size());
    for (const auto& event : ordered)
        result.emplace_back(event.row, event.value);
    return result;
}

} // namespace

auto sv_recipe_detail::base_events_for(const chart_document_t& chart, sv_recipe_output_t output,
                                       const measure_index_t& index)
    -> std::vector<authored_multiplier_t> {
    return output == sv_recipe_output_t::speeds
        ? ordered_values(chart.speeds, &speed_event_t::multiplier, index)
        : ordered_values(chart.scrolls, &scroll_event_t::multiplier, index);
}

auto sv_recipe_detail::base_value_at(const std::vector<authored_multiplier_t>& events,
                                     std::uint64_t row) -> long double {
    const auto found = std::upper_bound(
        events.begin(), events.end(), row,
        [](std::uint64_t sought, const auto& event) { return sought < event.row; });
    return found == events.begin() ? 1.0L : std::prev(found)->value;
}

auto sv_recipe_detail::bpm_values_for(const chart_document_t& chart, const measure_index_t& index)
    -> std::vector<authored_multiplier_t> {
    return ordered_values(chart.bpms, &bpm_event_t::beats_per_minute, index);
}

} // namespace wormedit
