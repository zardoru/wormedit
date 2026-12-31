#include <wormedit/core/virtual_canvas.h>

#include <algorithm>
#include <iterator>
#include <limits>
#include <ranges>

namespace wormedit {

auto virtual_canvas_t::measure_at(std::size_t number) const
    -> std::optional<virtual_canvas_measure_t> {
    if (number >= measure_count)
        return std::nullopt;
    if (number < authored_index.entries.size()) {
        const auto& entry = authored_index.entries[number];
        return virtual_canvas_measure_t{number, entry.absolute_begin_row, entry.row_capacity, true};
    }
    const auto offset = number - authored_index.entries.size();
    return virtual_canvas_measure_t{number,
                                    authored_index.total_rows + offset * default_measure_rows,
                                    default_measure_rows, false};
}

auto virtual_canvas_t::measure_containing(std::uint64_t row) const
    -> std::optional<virtual_canvas_measure_t> {
    if (row >= total_rows)
        return std::nullopt;
    if (row < authored_index.total_rows) {
        const auto after = std::ranges::upper_bound(authored_index.entries, row, {},
                                                    &measure_index_entry_t::absolute_begin_row);
        if (after == authored_index.entries.begin())
            return std::nullopt;
        return measure_at(static_cast<std::size_t>(
            std::distance(authored_index.entries.begin(), std::prev(after))));
    }
    if (default_measure_rows == 0)
        return std::nullopt;
    const auto number =
        authored_index.entries.size() + (row - authored_index.total_rows) / default_measure_rows;
    return measure_at(number);
}

auto virtual_tail_measure_limit(const chart_document_t& chart) -> std::size_t {
    if (chart.source_family == format_family_t::bms)
        return bms_addressable_measure_count;
    return chart.virtual_tail_measures == 0 ? 0
        : std::max(chart.measures.size(), static_cast<std::size_t>(chart.virtual_tail_measures));
}

auto has_chart_virtual_tail(const chart_document_t& chart) -> bool {
    return virtual_tail_measure_limit(chart) != 0;
}

void sync_virtual_tails(song_document_t& document) {
    if (document.charts.empty()) return;
    // Mirrors extend_charts_to_audio_end: only decodable music/BGM bounds a chart.
    const auto has_timed_bgm = std::ranges::any_of(document.resources, [&](const auto& resource) {
        const auto timed_role = std::ranges::find(resource.roles, resource_role_t::music) !=
                                    resource.roles.end() ||
                                std::ranges::find(resource.roles, resource_role_t::bgm) !=
                                    resource.roles.end();
        const auto asset = document.find_audio_asset(resource.asset);
        return timed_role && asset != nullptr && asset->stream.frame_count &&
               asset->stream.sample_rate != 0;
    });
    for (auto& chart : document.charts) {
        chart.virtual_tail_measures =
            chart.source_family != format_family_t::bms && !has_timed_bgm
                ? native_unanchored_virtual_measure_count
                : 0;
    }
}

namespace {

auto canvas_measure_count(const chart_document_t& chart) -> std::size_t {
    return std::max(chart.measures.size(), virtual_tail_measure_limit(chart));
}

} // namespace

auto virtual_canvas_t::row_extent(const chart_document_t& chart, std::uint64_t authored_rows)
    -> result_t<std::uint64_t, diagnostic_list_t> {
    const auto tail = canvas_measure_count(chart) - chart.measures.size();
    const auto default_rows = chart.divisions_per_standard_measure;
    if (default_rows == 0 ||
        tail > (std::numeric_limits<std::uint64_t>::max() - authored_rows) / default_rows) {
        return std::unexpected(diagnostic_list_t{{.severity = diagnostic_severity_t::error,
                                  .code = diagnostic_code_t::invalid_measure,
                                  .message = "virtual canvas row extent overflows",
                                  .object = std::nullopt}});
    }
    return authored_rows + tail * default_rows;
}

auto virtual_canvas_t::from(const chart_document_t& chart, measure_index_t authored_index)
    -> std::variant<virtual_canvas_t, diagnostic_list_t> {
    auto extent = row_extent(chart, authored_index.total_rows);
    if (!extent) return std::move(extent.error());
    return virtual_canvas_t{.authored_index = std::move(authored_index),
                            .measure_count = canvas_measure_count(chart),
                            .total_rows = *extent,
                            .default_measure_rows = chart.divisions_per_standard_measure};
}

auto build_virtual_canvas(const chart_document_t& chart)
    -> std::variant<virtual_canvas_t, diagnostic_list_t> {
    auto built = measure_index_t::from(chart);
    if (!built)
        return std::move(built.error());
    return virtual_canvas_t::from(chart, std::move(*built));
}

} // namespace wormedit
