#include <wormedit/core/rational.h>
#include "../core/checked_math.h"
#include <wormedit/core/timing.h>

#include "timing_internal.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>
#include <utility>

namespace wormedit {

using checked_math::magnitude;
using diagnostic_queries::has_errors;
using timing_arithmetic::add_exact;
using timing_arithmetic::subtract_exact;
using timing_arithmetic::try_normalize;
using timing_detail::compare_positive_fractions;
using timing_detail::compare_row_to_integer;
using timing_detail::error;
using timing_detail::fingerprint_mix;
using timing_detail::fingerprint_position;
using timing_detail::positive_fraction;
using timing_detail::timing_fingerprint;
using timing_detail::timing_seconds_at_row;
using timing_detail::warning;

namespace {

auto rational_progress(signed_rational_t elapsed, rational_t duration)
    -> std::optional<signed_rational_t> {
    const auto value = try_normalize(elapsed);
    if (!value || value->numerator < 0 || duration.denominator == 0) {
        return std::nullopt;
    }
    if (duration.numerator == 0) {
        return signed_rational_t{1, 1};
    }
    const auto comparison = compare_positive_fractions(
        magnitude(value->numerator), value->denominator, duration.numerator, duration.denominator);
    if (comparison >= 0) {
        return signed_rational_t{1, 1};
    }
    return positive_fraction({magnitude(value->numerator), duration.denominator},
                             {value->denominator, duration.numerator});
}

auto speed_segment_value(const speed_curve_segment_t& segment, signed_rational_t row,
                         signed_rational_t seconds, std::uint64_t divisions)
    -> std::optional<signed_rational_t> {
    if (segment.transition_duration.denominator == 0) {
        return std::nullopt;
    }
    if (segment.transition_duration.numerator == 0) {
        return try_normalize(segment.target_multiplier);
    }
    signed_rational_t elapsed;
    if (segment.transition_is_seconds) {
        const auto difference = subtract_exact(seconds, segment.begin_seconds);
        if (!difference || difference->numerator < 0) {
            return std::nullopt;
        }
        elapsed = *difference;
    } else {
        if (segment.begin_row > timing_arithmetic::positive_limit || divisions == 0) {
            return std::nullopt;
        }
        const auto row_delta =
            subtract_exact(row, {static_cast<std::int64_t>(segment.begin_row), 1});
        if (!row_delta || row_delta->numerator < 0) {
            return std::nullopt;
        }
        const auto beats = positive_fraction({magnitude(row_delta->numerator), 4},
                                             {row_delta->denominator, divisions});
        if (!beats) {
            return std::nullopt;
        }
        elapsed = *beats;
    }
    const auto progress = rational_progress(elapsed, segment.transition_duration);
    return progress
               ? timing_arithmetic::interpolate(segment.initial_multiplier, segment.target_multiplier, *progress)
               : std::nullopt;
}

auto scroll_speed_fingerprint(const chart_document_t& chart) -> std::uint64_t {
    auto fingerprint = timing_fingerprint(chart);
    for (const auto& event : chart.scrolls) {
        fingerprint_mix(fingerprint, event.id.value);
        fingerprint_position(fingerprint, event.position);
        fingerprint_mix(fingerprint, magnitude(event.multiplier.numerator));
        fingerprint_mix(fingerprint, event.multiplier.numerator < 0);
        fingerprint_mix(fingerprint, event.multiplier.denominator);
        fingerprint_mix(fingerprint, event.provenance.source_order);
    }
    for (const auto& event : chart.speeds) {
        fingerprint_mix(fingerprint, event.id.value);
        fingerprint_position(fingerprint, event.position);
        fingerprint_mix(fingerprint, event.multiplier.numerator);
        fingerprint_mix(fingerprint, event.multiplier.denominator);
        fingerprint_mix(fingerprint, event.transition_beats.numerator);
        fingerprint_mix(fingerprint, event.transition_beats.denominator);
        fingerprint_mix(fingerprint, event.transition_is_seconds);
        fingerprint_mix(fingerprint, event.provenance.source_order);
    }
    return fingerprint;
}

enum class scroll_speed_source_kind_t : std::uint8_t { scroll, speed };

struct positioned_scroll_speed_event_t {
    [[nodiscard]] auto sort_key() const {
        return std::tuple{row, source_order, insertion_order, id.value, static_cast<std::uint8_t>(kind)};
    }
    std::uint64_t row{};
    std::size_t insertion_order{};
    object_id_t id;
    std::size_t source_order{};
    scroll_speed_source_kind_t kind{scroll_speed_source_kind_t::scroll};
    const scroll_event_t* scroll{};
    const speed_event_t* speed{};
};

struct scroll_speed_event_context_t {
    const chart_document_t& chart;
    const timing_index_t& timing;
    const measure_index_t& measures;
    std::vector<timing_diagnostic_t>& diagnostics;
    std::vector<positioned_scroll_speed_event_t> events;
};

auto collect_scroll_events(scroll_speed_event_context_t& context) -> void {
    for (std::size_t order = 0; order < context.chart.scrolls.size(); ++order) {
        const auto& event = context.chart.scrolls[order];
        const auto row = context.measures.row_of(event.position);
        if (!row) {
            context.diagnostics.push_back(error(timing_error_code_t::position_out_of_range,
                                                "scroll event position is outside chart geometry",
                                                event.id));
            continue;
        }
        if (!try_normalize(event.multiplier)) {
            context.diagnostics.push_back(error(timing_error_code_t::invalid_scroll,
                                                "scroll multiplier must be a valid signed rational",
                                                event.id));
            continue;
        }
        const auto position_timing = context.timing.seconds_at(*row);
        if (!position_timing) {
            auto diagnostic = *position_timing.error;
            diagnostic.object = event.id;
            context.diagnostics.push_back(std::move(diagnostic));
            continue;
        }
        if (position_timing.inside_warp) {
            context.diagnostics.push_back(warning(
                timing_error_code_t::invalid_warp,
                "scroll event inside a half-open warp is suppressed by the scroll/speed evaluator",
                event.id));
            continue;
        }
        context.events.push_back({.row = *row,
                                  .insertion_order = order,
                                  .id = event.id,
                                  .source_order = event.provenance.source_order,
                                  .kind = scroll_speed_source_kind_t::scroll,
                                  .scroll = &event});
    }
}

auto collect_speed_events(scroll_speed_event_context_t& context) -> void {
    for (std::size_t order = 0; order < context.chart.speeds.size(); ++order) {
        const auto& event = context.chart.speeds[order];
        const auto row = context.measures.row_of(event.position);
        if (!row) {
            context.diagnostics.push_back(error(timing_error_code_t::position_out_of_range,
                                                "speed event position is outside chart geometry",
                                                event.id));
            continue;
        }
        if (event.multiplier.numerator < 0 || event.multiplier.denominator == 0 ||
            event.transition_beats.denominator == 0) {
            context.diagnostics.push_back(
                error(timing_error_code_t::invalid_speed,
                      "speed multiplier and duration must be bounded valid rationals", event.id));
            continue;
        }
        const auto position_timing = context.timing.seconds_at(*row);
        if (!position_timing) {
            auto diagnostic = *position_timing.error;
            diagnostic.object = event.id;
            context.diagnostics.push_back(std::move(diagnostic));
            continue;
        }
        if (position_timing.inside_warp) {
            context.diagnostics.push_back(warning(
                timing_error_code_t::invalid_warp,
                "speed event inside a half-open warp is suppressed by the scroll/speed evaluator",
                event.id));
            continue;
        }
        if (*row > timing_arithmetic::positive_limit) {
            context.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                                                "speed event row exceeds exact query bounds",
                                                event.id));
            continue;
        }
        context.events.push_back({.row = *row,
                                  .insertion_order = order,
                                  .id = event.id,
                                  .source_order = event.provenance.source_order,
                                  .kind = scroll_speed_source_kind_t::speed,
                                  .speed = &event});
    }
}

auto append_speed_segment(scroll_speed_event_context_t& context, scroll_speed_index_t& index,
                          const positioned_scroll_speed_event_t& positioned) -> bool {
    const auto query_time =
        context.timing.seconds_at(positioned.row, timing_boundary_side_t::event);
    if (!query_time) {
        auto diagnostic = *query_time.error;
        diagnostic.object = positioned.id;
        context.diagnostics.push_back(std::move(diagnostic));
        return false;
    }
    auto initial_multiplier = signed_rational_t{1, 1};
    if (!index.speed_segments.empty()) {
        const auto current = speed_segment_value(
            index.speed_segments.back(), {static_cast<std::int64_t>(positioned.row), 1},
            *query_time.seconds, context.chart.divisions_per_standard_measure);
        if (!current) {
            context.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                                                "speed transition retargeting exceeds exact bounds",
                                                positioned.id));
            return false;
        }
        initial_multiplier = *current;
    }
    const auto& source = *positioned.speed;
    const auto target = try_normalize(
        {static_cast<std::int64_t>(source.multiplier.numerator), source.multiplier.denominator});
    if (!target) {
        context.diagnostics.push_back(error(timing_error_code_t::invalid_speed,
                                            "speed multiplier cannot be normalized",
                                            positioned.id));
        return false;
    }
    index.speed_segments.push_back({.begin_row = positioned.row,
                                    .end_row = context.measures.total_rows,
                                    .begin_seconds = *query_time.seconds,
                                    .initial_multiplier = initial_multiplier,
                                    .target_multiplier = *target,
                                    .transition_duration = source.transition_beats,
                                    .transition_is_seconds = source.transition_is_seconds,
                                    .source_event = positioned.id,
                                    .source_order = positioned.source_order});
    return true;
}

auto compile_scroll_speed_segments(scroll_speed_event_context_t& context,
                                   scroll_speed_index_t& index) -> bool {
    for (const auto& positioned : context.events) {
        if (positioned.kind == scroll_speed_source_kind_t::scroll) {
            index.scroll_segments.push_back(
                {.begin_row = positioned.row,
                 .end_row = context.measures.total_rows,
                 .multiplier = *try_normalize(positioned.scroll->multiplier),
                 .source_event = positioned.id,
                 .source_order = positioned.source_order});
            continue;
        }
        if (!append_speed_segment(context, index, positioned)) {
            return false;
        }
    }
    for (auto segment = std::size_t{}; segment < index.scroll_segments.size(); ++segment) {
        if (segment + 1 < index.scroll_segments.size()) {
            index.scroll_segments[segment].end_row = index.scroll_segments[segment + 1].begin_row;
        }
    }
    for (auto segment = std::size_t{}; segment < index.speed_segments.size(); ++segment) {
        if (segment + 1 < index.speed_segments.size()) {
            index.speed_segments[segment].end_row = index.speed_segments[segment + 1].begin_row;
        }
    }
    return true;
}

auto append_speed_completion_boundary(const scroll_speed_event_context_t& context,
                                      const speed_curve_segment_t& segment,
                                      std::vector<signed_rational_t>& boundaries) -> void {
    if (segment.transition_duration.numerator == 0) {
        return;
    }
    if (!segment.transition_is_seconds) {
        const auto transition_rows = positive_fraction(
            {segment.transition_duration.numerator, context.chart.divisions_per_standard_measure},
            {segment.transition_duration.denominator, 4});
        const auto end_row =
            transition_rows
                ? add_exact({static_cast<std::int64_t>(segment.begin_row), 1}, *transition_rows)
                : std::nullopt;
        if (end_row) {
            const auto in_chart = compare_row_to_integer(*end_row, context.measures.total_rows);
            if (in_chart && *in_chart < 0) {
                boundaries.push_back(*end_row);
            }
        }
        return;
    }
    auto numerator = segment.transition_duration.numerator;
    auto denominator = segment.transition_duration.denominator;
    const auto divisor = std::gcd(numerator, denominator);
    numerator /= divisor;
    denominator /= divisor;
    if (numerator > timing_arithmetic::positive_limit) {
        return;
    }
    const auto completion_time =
        add_exact(segment.begin_seconds, {static_cast<std::int64_t>(numerator), denominator});
    if (!completion_time) {
        return;
    }
    const auto position = context.timing.row_at(*completion_time);
    if (!position || !position.absolute_row) {
        return;
    }
    const auto in_chart =
        compare_row_to_integer(*position.absolute_row, context.measures.total_rows);
    const auto after_start =
        timing_arithmetic::compare(*position.absolute_row, {static_cast<std::int64_t>(segment.begin_row), 1});
    if (in_chart && *in_chart < 0 && after_start && *after_start > 0) {
        boundaries.push_back(*position.absolute_row);
    }
}

auto build_displacement_boundaries(scroll_speed_event_context_t& context,
                                   const scroll_speed_index_t& index,
                                   scroll_speed_build_options_t options,
                                   std::vector<signed_rational_t>& boundaries) -> bool {
    boundaries.push_back({0, 1});
    boundaries.push_back({static_cast<std::int64_t>(context.measures.total_rows), 1});
    for (const auto& row : context.timing.rows) {
        boundaries.push_back({static_cast<std::int64_t>(row.absolute_row), 1});
    }
    for (const auto& segment : index.scroll_segments) {
        boundaries.push_back({static_cast<std::int64_t>(segment.begin_row), 1});
    }
    for (const auto& segment : index.speed_segments) {
        boundaries.push_back({static_cast<std::int64_t>(segment.begin_row), 1});
        append_speed_completion_boundary(context, segment, boundaries);
    }
    std::ranges::sort(boundaries, [](signed_rational_t left, signed_rational_t right) {
        const auto comparison = timing_arithmetic::compare(left, right);
        return comparison && *comparison < 0;
    });
    boundaries.erase(std::unique(boundaries.begin(), boundaries.end(),
                                 [](signed_rational_t left, signed_rational_t right) {
                                     const auto comparison = timing_arithmetic::compare(left, right);
                                     return comparison && *comparison == 0;
                                 }),
                     boundaries.end());
    if (boundaries.size() < 2 || boundaries.size() - 1 > options.maximum_segments) {
        context.diagnostics.push_back(
            error(timing_error_code_t::capacity_exceeded,
                  "scroll displacement segment count exceeds the configured cap"));
        return false;
    }
    return true;
}

auto scroll_speed_components_at(scroll_speed_event_context_t& context,
                                const scroll_speed_index_t& index, signed_rational_t row,
                                timing_boundary_side_t side)
    -> std::optional<std::pair<signed_rational_t, signed_rational_t>> {
    const auto query_time = timing_seconds_at_row(context.timing, row, side);
    if (!query_time) {
        context.diagnostics.push_back(*query_time.error);
        return std::nullopt;
    }
    const auto before_event_side = side == timing_boundary_side_t::before_delays;
    const auto find_segment = [&](const auto& segments) {
        return std::upper_bound(
            segments.begin(), segments.end(), row,
            [&](signed_rational_t query, const auto& segment) {
                const auto comparison = compare_row_to_integer(query, segment.begin_row);
                return comparison && (*comparison < 0 || (*comparison == 0 && before_event_side));
            });
    };
    auto scroll = signed_rational_t{1, 1};
    const auto scroll_after = find_segment(index.scroll_segments);
    if (scroll_after != index.scroll_segments.begin()) {
        scroll = std::prev(scroll_after)->multiplier;
    }
    auto speed = signed_rational_t{1, 1};
    const auto speed_after = find_segment(index.speed_segments);
    if (speed_after != index.speed_segments.begin()) {
        const auto& segment = *std::prev(speed_after);
        const auto value = speed_segment_value(segment, row, *query_time.seconds,
                                               index.divisions_per_standard_measure);
        if (!value) {
            context.diagnostics.push_back(error(
                timing_error_code_t::arithmetic_overflow,
                "scroll displacement speed evaluation exceeds exact bounds", segment.source_event));
            return std::nullopt;
        }
        speed = *value;
    }
    return std::pair{scroll, speed};
}

// The multiplier that covers a span whose speed ramps linearly from begin to end.
auto average_effective_multiplier(signed_rational_t scroll, signed_rational_t speed_begin,
                                  signed_rational_t speed_end) -> std::optional<signed_rational_t> {
    const auto speed_sum = add_exact(speed_begin, speed_end);
    const auto average_speed = speed_sum ? timing_arithmetic::multiply(*speed_sum, {1, 2}) : std::nullopt;
    return average_speed ? timing_arithmetic::multiply(scroll, *average_speed) : std::nullopt;
}

// Scroll displacement after moving a signed row distance at one effective multiplier. Multipliers
// imported from decimals leave large, unrelated denominators that overflow the exact sum, above all
// at a chart cursor between grid rows; that sum is then rounded to 1e-12 beats.
auto displacement_after(signed_rational_t begin, signed_rational_t effective,
                        signed_rational_t row_distance, std::uint64_t divisions)
    -> std::optional<signed_rational_t> {
    const auto beats = timing_arithmetic::multiply(row_distance, {4, divisions});
    const auto delta = beats ? timing_arithmetic::multiply(effective, *beats) : std::nullopt;
    const auto exact = delta ? add_exact(begin, *delta) : std::nullopt;
    if (exact) {
        return exact;
    }
    const auto begin_ticks = timing_arithmetic::clock_ticks(begin);
    const auto delta_ticks = timing_arithmetic::rounded_factor_ratio(
        {magnitude(row_distance.numerator), 4, magnitude(effective.numerator),
         timing_arithmetic::clock_quantum},
        {row_distance.denominator, divisions, effective.denominator});
    if (!begin_ticks || !delta_ticks) {
        return std::nullopt;
    }
    const bool is_backwards = (row_distance.numerator < 0) != (effective.numerator < 0);
    const auto ticks = is_backwards ? timing_arithmetic::retreat_ticks(*begin_ticks, *delta_ticks)
                                    : timing_arithmetic::advance_ticks(*begin_ticks, *delta_ticks);
    return ticks ? std::optional{timing_arithmetic::clock_value(*ticks)} : std::nullopt;
}

auto append_displacement_segment(scroll_speed_event_context_t& context, scroll_speed_index_t& index,
                                 signed_rational_t begin_row, signed_rational_t end_row,
                                 signed_rational_t& cumulative_displacement) -> bool {
    const auto begin_components =
        scroll_speed_components_at(context, index, begin_row, timing_boundary_side_t::after_stops);
    const auto end_components =
        scroll_speed_components_at(context, index, end_row, timing_boundary_side_t::before_delays);
    if (!begin_components || !end_components) {
        return false;
    }
    const auto row_width = subtract_exact(end_row, begin_row);
    const auto midpoint_delta = row_width ? timing_arithmetic::multiply(*row_width, {1, 2}) : std::nullopt;
    const auto midpoint = midpoint_delta ? add_exact(begin_row, *midpoint_delta) : std::nullopt;
    const auto midpoint_time =
        midpoint ? timing_seconds_at_row(context.timing, *midpoint, timing_boundary_side_t::event)
                 : timing_query_result_t{};
    if (!midpoint_time) {
        if (midpoint_time.error) {
            context.diagnostics.push_back(*midpoint_time.error);
        } else {
            context.diagnostics.push_back(
                error(timing_error_code_t::arithmetic_overflow,
                      "scroll displacement midpoint exceeds exact bounds"));
        }
        return false;
    }
    const bool warped = midpoint_time.inside_warp;
    index.displacement_segments.push_back({.begin_row = begin_row,
                                           .end_row = end_row,
                                           .cumulative_begin_beats = cumulative_displacement,
                                           .scroll_multiplier = begin_components->first,
                                           .speed_begin_multiplier = begin_components->second,
                                           .warped = warped});
    if (warped) {
        return true;
    }
    const auto effective = average_effective_multiplier(
        begin_components->first, begin_components->second, end_components->second);
    const auto next_cumulative =
        effective ? displacement_after(cumulative_displacement, *effective, *row_width,
                                       context.chart.divisions_per_standard_measure)
                  : std::nullopt;
    if (!next_cumulative) {
        context.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                                            "scroll displacement exceeds exact arithmetic bounds"));
        return false;
    }
    cumulative_displacement = *next_cumulative;
    return true;
}

auto compile_displacement_segments(scroll_speed_event_context_t& context,
                                   scroll_speed_index_t& index,
                                   const std::vector<signed_rational_t>& boundaries) -> bool {
    auto cumulative_displacement = signed_rational_t{};
    index.displacement_segments.reserve(boundaries.size() - 1);
    for (auto boundary = std::size_t{}; boundary + 1 < boundaries.size(); ++boundary) {
        if (!append_displacement_segment(context, index, boundaries[boundary],
                                         boundaries[boundary + 1], cumulative_displacement)) {
            return false;
        }
    }
    index.total_displacement_beats = cumulative_displacement;
    return true;
}

} // namespace

auto scroll_speed_index_t::from(const chart_document_t& chart, const timing_index_t& timing,
                              scroll_speed_build_options_t options) -> scroll_speed_build_outcome_t {
    scroll_speed_build_outcome_t result{};
    const auto built_measures = measure_index_t::from(chart);
    if (!built_measures) {
        result.diagnostics.push_back(error(timing_error_code_t::invalid_document,
                                           "scroll/speed chart measure geometry is invalid"));
        return result;
    }
    const auto& measures = *built_measures;
    if (timing.divisions_per_standard_measure != chart.divisions_per_standard_measure ||
        timing.total_rows != measures.total_rows || timing.rows.empty() ||
        timing.total_rows > timing_arithmetic::positive_limit ||
        timing.source_fingerprint != timing_fingerprint(chart)) {
        result.diagnostics.push_back(
            error(timing_error_code_t::invalid_document,
                  "scroll/speed compilation requires a current timing index"));
        return result;
    }
    if (options.maximum_segments == 0) {
        result.diagnostics.push_back(
            error(timing_error_code_t::capacity_exceeded, "scroll/speed segment capacity is zero"));
        return result;
    }
    if (timing.rows.size() > options.maximum_timing_boundaries) {
        result.diagnostics.push_back(
            error(timing_error_code_t::capacity_exceeded,
                  "timing boundary count exceeds the scroll/speed evaluator cap"));
        return result;
    }
    if (chart.scrolls.size() > options.maximum_events ||
        chart.speeds.size() > options.maximum_events - chart.scrolls.size()) {
        result.diagnostics.push_back(error(timing_error_code_t::capacity_exceeded,
                                           "scroll/speed event count exceeds the configured cap"));
        return result;
    }
    if (chart.scrolls.size() >= options.maximum_segments ||
        chart.speeds.size() > options.maximum_segments - 1 - chart.scrolls.size()) {
        result.diagnostics.push_back(
            error(timing_error_code_t::capacity_exceeded,
                  "scroll/speed segment count exceeds the configured cap"));
        return result;
    }

    auto event_context = scroll_speed_event_context_t{.chart = chart, .timing = timing, .measures = measures, .diagnostics = result.diagnostics};
    event_context.events.reserve(chart.scrolls.size() + chart.speeds.size());
    collect_scroll_events(event_context);
    collect_speed_events(event_context);
    auto& events = event_context.events;
    if (has_errors(result.diagnostics)) {
        return result;
    }
    std::ranges::stable_sort(events, {}, &positioned_scroll_speed_event_t::sort_key);

    scroll_speed_index_t index{
        .divisions_per_standard_measure = chart.divisions_per_standard_measure,
        .total_rows = measures.total_rows,
        .timing_source_fingerprint = timing.source_fingerprint,
        .source_fingerprint = scroll_speed_fingerprint(chart),
    };
    index.scroll_segments.reserve(chart.scrolls.size() + 1);
    index.speed_segments.reserve(chart.speeds.size());
    index.scroll_segments.push_back(
        {.begin_row = 0, .end_row = measures.total_rows, .multiplier = {1, 1}});
    if (!compile_scroll_speed_segments(event_context, index)) {
        return result;
    }

    std::vector<signed_rational_t> displacement_boundaries;
    if (!build_displacement_boundaries(event_context, index, options, displacement_boundaries)) {
        return result;
    }

    if (!compile_displacement_segments(event_context, index, displacement_boundaries)) {
        return result;
    }
    result.value = std::move(index);
    return result;
}

auto scroll_speed_build_result_t::from(scroll_speed_build_outcome_t&& outcome) -> scroll_speed_build_result_t {
    return {.index = std::move(outcome.value), .diagnostics = std::move(outcome.diagnostics)};
}

auto build_scroll_speed_index(const chart_document_t& chart, const timing_index_t& timing,
                              scroll_speed_build_options_t options) -> scroll_speed_build_result_t {
    return scroll_speed_build_result_t::from(scroll_speed_index_t::from(chart, timing, options));
}

auto is_scroll_speed_index_current(const scroll_speed_index_t& index, const chart_document_t& chart,
                                const timing_index_t& timing) -> bool {
    return index.divisions_per_standard_measure == chart.divisions_per_standard_measure &&
           timing.divisions_per_standard_measure == chart.divisions_per_standard_measure &&
           index.divisions_per_standard_measure == timing.divisions_per_standard_measure &&
           index.total_rows == timing.total_rows &&
           index.timing_source_fingerprint == timing.source_fingerprint &&
           timing.source_fingerprint == timing_fingerprint(chart) &&
           index.source_fingerprint == scroll_speed_fingerprint(chart);
}

namespace {

auto scroll_displacement_at(const scroll_speed_index_t& index, signed_rational_t row,
                            signed_rational_t speed_multiplier)
    -> std::variant<signed_rational_t, timing_diagnostic_t> {
    const auto at_chart_end = compare_row_to_integer(row, index.total_rows);
    if (!at_chart_end) {
        return error(timing_error_code_t::invalid_document,
                     "scroll/speed query row cannot be compared exactly");
    }
    if (*at_chart_end >= 0) {
        return index.total_displacement_beats;
    }
    const auto after_segment = std::upper_bound(
        index.displacement_segments.begin(), index.displacement_segments.end(), row,
        [](signed_rational_t query, const scroll_displacement_segment_t& segment) {
            const auto comparison = timing_arithmetic::compare(query, segment.begin_row);
            return comparison && *comparison < 0;
        });
    if (after_segment == index.displacement_segments.begin()) {
        return error(timing_error_code_t::invalid_document,
                     "scroll displacement index has no containing segment");
    }
    const auto& segment = *std::prev(after_segment);
    const auto begin_comparison = timing_arithmetic::compare(row, segment.begin_row);
    const auto end_comparison = timing_arithmetic::compare(row, segment.end_row);
    if (!begin_comparison || !end_comparison || *begin_comparison < 0 || *end_comparison > 0) {
        return error(timing_error_code_t::invalid_document,
                     "scroll displacement segment does not contain the query row");
    }
    if (segment.warped || *begin_comparison <= 0) {
        return segment.cumulative_begin_beats;
    }
    const auto row_distance = subtract_exact(row, segment.begin_row);
    const auto effective = average_effective_multiplier(
        segment.scroll_multiplier, segment.speed_begin_multiplier, speed_multiplier);
    const auto accumulated =
        row_distance && effective
            ? displacement_after(segment.cumulative_begin_beats, *effective, *row_distance,
                                 index.divisions_per_standard_measure)
            : std::nullopt;
    if (!accumulated) {
        return error(timing_error_code_t::arithmetic_overflow,
                     "scroll displacement query exceeds exact arithmetic bounds");
    }
    return *accumulated;
}

struct scroll_speed_begin_less_t {
    [[nodiscard]] static auto from(bool before_event_side) -> scroll_speed_begin_less_t {
        return {.before_event_side = before_event_side};
    }
    template <class Segment>
    [[nodiscard]] auto operator()(signed_rational_t query, const Segment& segment) const -> bool {
        const auto comparison = compare_row_to_integer(query, segment.begin_row);
        return comparison && (*comparison < 0 || (*comparison == 0 && before_event_side));
    }
    bool before_event_side{};
};

template <class Segment>
auto find_scroll_speed_segment(const std::vector<Segment>& segments, signed_rational_t row,
                                bool before_event_side) -> typename std::vector<Segment>::const_iterator {
    return std::upper_bound(segments.begin(), segments.end(), row,
                            scroll_speed_begin_less_t::from(before_event_side));
}

auto extrapolated_scroll_speed_before_chart(const scroll_speed_index_t& index,
                                            const timing_index_t& timing, signed_rational_t row)
    -> scroll_speed_query_result_t {
    const auto at_zero = scroll_speed_at(index, timing, {0, 1}, timing_boundary_side_t::event);
    const auto displacement =
        at_zero ? displacement_after(at_zero.state->displacement_beats,
                                     at_zero.state->effective_multiplier, row,
                                     index.divisions_per_standard_measure)
                : std::nullopt;
    if (!at_zero || !displacement) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "pre-zero scroll extrapolation exceeds exact bounds")};
    }
    const auto render_displacement = to_double(*displacement);
    if (!std::isfinite(render_displacement)) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "pre-zero scroll displacement is not finite for rendering")};
    }
    auto state = *at_zero.state;
    state.displacement_beats = *displacement;
    state.render_displacement_beats = render_displacement;
    return {.state = state};
}

} // namespace

auto scroll_speed_state_t::from(const scroll_speed_index_t& index, const timing_index_t& timing,
                     signed_rational_t absolute_row, timing_boundary_side_t side,
                     bool extrapolate_before_chart) -> scroll_speed_query_outcome_t {
    if (index.divisions_per_standard_measure != timing.divisions_per_standard_measure ||
        index.total_rows != timing.total_rows ||
        index.timing_source_fingerprint != timing.source_fingerprint) {
        return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::invalid_document,
                               "scroll/speed index does not match the timing index")});
    }
    const auto row = try_normalize(absolute_row);
    if (!row) {
        return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::invalid_document,
                               "scroll/speed query requires a valid rational row")});
    }
    if (row->numerator < 0 && extrapolate_before_chart) {
        auto report = extrapolated_scroll_speed_before_chart(index, timing, *row);
        return timing_query_value_t<scroll_speed_state_t>::from(std::move(report.state), std::move(report.error));
    }
    const auto query_time = timing_seconds_at_row(timing, *row, side);
    if (!query_time) {
        return std::unexpected(std::optional<timing_diagnostic_t>{*query_time.error});
    }
    const auto before_event_side = side == timing_boundary_side_t::before_delays;
    auto scroll_multiplier = signed_rational_t{1, 1};
    const auto scroll_after = find_scroll_speed_segment(index.scroll_segments, *row, before_event_side);
    if (scroll_after != index.scroll_segments.begin()) {
        scroll_multiplier = std::prev(scroll_after)->multiplier;
    }
    auto speed_multiplier = signed_rational_t{1, 1};
    const auto speed_after = find_scroll_speed_segment(index.speed_segments, *row, before_event_side);
    if (speed_after != index.speed_segments.begin()) {
        const auto& segment = *std::prev(speed_after);
        const auto value = speed_segment_value(segment, *row, *query_time.seconds,
                                               index.divisions_per_standard_measure);
        if (!value) {
            return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::arithmetic_overflow,
                                   "speed curve evaluation exceeds exact arithmetic bounds",
                                   segment.source_event)});
        }
        speed_multiplier = *value;
    }
    const auto effective = timing_arithmetic::multiply(scroll_multiplier, speed_multiplier);
    if (!effective) {
        return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::arithmetic_overflow,
                               "effective scroll multiplier exceeds exact arithmetic bounds")});
    }
    const auto displacement_result = scroll_displacement_at(index, *row, speed_multiplier);
    if (const auto* failure = std::get_if<timing_diagnostic_t>(&displacement_result)) {
        return std::unexpected(std::optional<timing_diagnostic_t>{*failure});
    }
    const auto displacement = std::get<signed_rational_t>(displacement_result);
    const auto render_multiplier =
        to_double(*effective);
    const auto render_displacement =
        to_double(displacement);
    if (!std::isfinite(render_multiplier) || !std::isfinite(render_displacement)) {
        return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::arithmetic_overflow,
                               "scroll multiplier or displacement is not finite for rendering")});
    }
    return timing_query_value_t<scroll_speed_state_t>::from(scroll_speed_state_t{.scroll_multiplier = scroll_multiplier,
                                          .speed_multiplier = speed_multiplier,
                                          .effective_multiplier = *effective,
                                          .displacement_beats = displacement,
                                          .render_multiplier = render_multiplier,
                                          .render_displacement_beats = render_displacement});
}

auto scroll_speed_query_result_t::from(scroll_speed_query_outcome_t&& outcome) -> scroll_speed_query_result_t {
    if (outcome) return {.state = std::move(outcome->value), .error = std::move(outcome->metadata)};
    return {.state = std::nullopt, .error = std::move(outcome.error())};
}

auto scroll_speed_at(const scroll_speed_index_t& index, const timing_index_t& timing,
                     signed_rational_t row, timing_boundary_side_t side, bool extrapolate_before_chart)
    -> scroll_speed_query_result_t {
    return scroll_speed_query_result_t::from(
        scroll_speed_state_t::from(index, timing, row, side, extrapolate_before_chart));
}

namespace {

struct transition_span_context_t {
    const scroll_speed_index_t& index;
    const timing_index_t& timing;
    const speed_curve_segment_t& segment;
    signed_rational_t begin_row;
    signed_rational_t cap_row;
    signed_rational_t cap_seconds;
    bool replaced;
};

struct transition_span_end_t {
    signed_rational_t row;
    signed_rational_t seconds;
    bool clipped{};
};

auto seconds_transition_end(const transition_span_context_t& context)
    -> std::variant<transition_span_end_t, timing_diagnostic_t> {
    const auto& duration = context.segment.transition_duration;
    const auto available = subtract_exact(context.cap_seconds, context.segment.begin_seconds);
    if (!available || available->numerator < 0) {
        return error(timing_error_code_t::arithmetic_overflow,
                     "SPEEDS transition end exceeds exact timing bounds",
                     context.segment.source_event);
    }
    const auto comparison =
        compare_positive_fractions(duration.numerator, duration.denominator,
                                   magnitude(available->numerator), available->denominator);
    if (comparison >= 0) {
        return transition_span_end_t{context.cap_row, context.cap_seconds, comparison > 0};
    }
    auto numerator = duration.numerator;
    auto denominator = duration.denominator;
    const auto divisor = std::gcd(numerator, denominator);
    numerator /= divisor;
    denominator /= divisor;
    if (numerator > timing_arithmetic::positive_limit) {
        return error(timing_error_code_t::arithmetic_overflow,
                     "SPEEDS transition duration exceeds exact timing bounds",
                     context.segment.source_event);
    }
    const auto natural_end = add_exact(context.segment.begin_seconds,
                                       {static_cast<std::int64_t>(numerator), denominator});
    if (!natural_end) {
        return error(timing_error_code_t::arithmetic_overflow,
                     "SPEEDS transition end exceeds exact timing bounds",
                     context.segment.source_event);
    }
    const auto position = context.timing.row_at(*natural_end);
    if (!position) {
        return error(position.error->code, position.error->message, context.segment.source_event);
    }
    return transition_span_end_t{*position.absolute_row, *natural_end, false};
}

auto rows_transition_end(const transition_span_context_t& context)
    -> std::variant<transition_span_end_t, timing_diagnostic_t> {
    const auto& duration = context.segment.transition_duration;
    const auto available_rows = subtract_exact(context.cap_row, context.begin_row);
    const auto available_beats =
        available_rows && available_rows->numerator >= 0
            ? positive_fraction(
                  {magnitude(available_rows->numerator), 4},
                  {available_rows->denominator, context.index.divisions_per_standard_measure})
            : std::nullopt;
    if (!available_rows || !available_beats) {
        return error(timing_error_code_t::arithmetic_overflow,
                     "SPEEDS transition span exceeds exact row bounds",
                     context.segment.source_event);
    }
    const auto comparison = compare_positive_fractions(duration.numerator, duration.denominator,
                                                       magnitude(available_beats->numerator),
                                                       available_beats->denominator);
    if (comparison > 0) {
        if (context.replaced) {
            return transition_span_end_t{context.cap_row, context.cap_seconds, true};
        }
        const auto arrival = timing_seconds_at_row(context.timing, context.cap_row,
                                                   timing_boundary_side_t::before_delays);
        if (!arrival) {
            return error(arrival.error->code, arrival.error->message, context.segment.source_event);
        }
        return transition_span_end_t{context.cap_row, *arrival.seconds, true};
    }
    const auto transition_rows =
        positive_fraction({duration.numerator, context.index.divisions_per_standard_measure},
                          {duration.denominator, 4});
    const auto natural_end =
        transition_rows ? add_exact(context.begin_row, *transition_rows) : std::nullopt;
    if (!natural_end) {
        return error(timing_error_code_t::arithmetic_overflow,
                     "SPEEDS transition end exceeds exact row bounds",
                     context.segment.source_event);
    }
    const auto arrival =
        timing_seconds_at_row(context.timing, *natural_end, timing_boundary_side_t::before_delays);
    if (!arrival) {
        return error(arrival.error->code, arrival.error->message, context.segment.source_event);
    }
    return transition_span_end_t{*natural_end, *arrival.seconds, false};
}

auto scroll_speed_transition_span_at(const scroll_speed_index_t& index,
                                     const timing_index_t& timing,
                                     std::vector<speed_curve_segment_t>::const_iterator segment)
    -> scroll_speed_transition_span_outcome_t {
    const auto source_event = segment->source_event;
    if (segment->begin_row > segment->end_row || segment->end_row > index.total_rows ||
        segment->begin_row > timing_arithmetic::positive_limit ||
        segment->transition_duration.denominator == 0) {
        return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::invalid_document,
                          "compiled SPEEDS transition span is invalid", source_event)});
    }

    const auto begin_row = signed_rational_t{static_cast<std::int64_t>(segment->begin_row), 1};
    const auto begin_seconds = segment->begin_seconds;
    const auto duration = segment->transition_duration;
    if (duration.numerator == 0) {
        return timing_query_value_t<scroll_speed_transition_span_t>::from(scroll_speed_transition_span_t{.source_event = source_event,
                                                       .begin_row = begin_row,
                                                       .end_row = begin_row,
                                                       .begin_seconds = begin_seconds,
                                                       .end_seconds = begin_seconds,
                                                       .transition_is_seconds =
                                                           segment->transition_is_seconds,
                                                       .clipped = false});
    }

    const auto next_segment = std::next(segment);
    const bool replaced = next_segment != index.speed_segments.end();
    const auto cap_row = signed_rational_t{static_cast<std::int64_t>(segment->end_row), 1};
    const auto cap_side =
        replaced ? timing_boundary_side_t::event
                 : (segment->transition_is_seconds ? timing_boundary_side_t::after_stops
                                                   : timing_boundary_side_t::before_delays);
    const auto cap_time = timing_seconds_at_row(timing, cap_row, cap_side);
    if (!cap_time) {
        return std::unexpected(std::optional<timing_diagnostic_t>{error(cap_time.error->code, cap_time.error->message, source_event)});
    }

    const auto context = transition_span_context_t{
        index, timing, *segment, begin_row, cap_row, *cap_time.seconds, replaced};
    const auto end = segment->transition_is_seconds ? seconds_transition_end(context)
                                                    : rows_transition_end(context);
    if (const auto* failure = std::get_if<timing_diagnostic_t>(&end)) {
        return std::unexpected(std::optional<timing_diagnostic_t>{*failure});
    }
    const auto& resolved = std::get<transition_span_end_t>(end);

    return timing_query_value_t<scroll_speed_transition_span_t>::from(scroll_speed_transition_span_t{.source_event = source_event,
                                                   .begin_row = begin_row,
                                                   .end_row = resolved.row,
                                                   .begin_seconds = begin_seconds,
                                                   .end_seconds = resolved.seconds,
                                                   .transition_is_seconds =
                                                       segment->transition_is_seconds,
                                                   .clipped = resolved.clipped});
}

auto is_scroll_speed_span_index_current(const scroll_speed_index_t& index,
                                     const timing_index_t& timing) -> bool {
    return index.divisions_per_standard_measure == timing.divisions_per_standard_measure &&
           index.total_rows == timing.total_rows &&
           index.timing_source_fingerprint == timing.source_fingerprint;
}

} // namespace

auto scroll_speed_transition_span_t::from(const scroll_speed_index_t& index, const timing_index_t& timing,
                                  object_id_t source_event)
    -> scroll_speed_transition_span_outcome_t {
    if (!is_scroll_speed_span_index_current(index, timing)) {
        return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::invalid_document,
                          "scroll/speed index does not match the timing index", source_event)});
    }
    const auto segment =
        std::ranges::find(index.speed_segments, source_event, &speed_curve_segment_t::source_event);
    if (segment == index.speed_segments.end()) {
        return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::position_out_of_range,
                          "SPEEDS object is not present in the compiled index", source_event)});
    }
    return scroll_speed_transition_span_at(index, timing, segment);
}

auto scroll_speed_transition_span_result_t::from(scroll_speed_transition_span_outcome_t&& outcome)
    -> scroll_speed_transition_span_result_t {
    if (outcome) return {.span = std::move(outcome->value), .error = std::move(outcome->metadata)};
    return {.span = std::nullopt, .error = std::move(outcome.error())};
}

auto scroll_speed_transition_span(const scroll_speed_index_t& index, const timing_index_t& timing,
                                  object_id_t source_event) -> scroll_speed_transition_span_result_t {
    return scroll_speed_transition_span_result_t::from(
        scroll_speed_transition_span_t::from(index, timing, source_event));
}

auto scroll_speed_transition_spans_t::from(const scroll_speed_index_t& index, const timing_index_t& timing,
                                   scroll_speed_transition_spans_options_t options)
    -> scroll_speed_transition_spans_outcome_t {
    scroll_speed_transition_spans_outcome_t result{};
    if (!is_scroll_speed_span_index_current(index, timing)) {
        result.diagnostics.push_back(error(timing_error_code_t::invalid_document,
                                           "scroll/speed index does not match the timing index"));
        return result;
    }

    const auto count = std::min(index.speed_segments.size(), options.maximum_spans);
    result.value.truncated = count < index.speed_segments.size();
    result.value.spans.reserve(count);
    const auto first = index.speed_segments.cbegin();
    for (std::size_t position = 0; position < count; ++position) {
        const auto span = scroll_speed_transition_span_result_t::from(scroll_speed_transition_span_at(
            index, timing, first + static_cast<std::ptrdiff_t>(position)));
        if (!span.span) {
            result.diagnostics.push_back(
                span.error.value_or(error(timing_error_code_t::invalid_document,
                                          "SPEEDS transition span could not be built")));
            break;
        }
        result.value.spans.push_back(*span.span);
    }
    if (result.value.truncated) {
        result.diagnostics.push_back(
            warning(timing_error_code_t::capacity_exceeded,
                    "SPEEDS transition spans were truncated at the configured cap"));
    }
    return result;
}

auto scroll_speed_transition_spans_result_t::from(scroll_speed_transition_spans_outcome_t&& outcome)
    -> scroll_speed_transition_spans_result_t {
    return {.spans = std::move(outcome.value.spans), .diagnostics = std::move(outcome.diagnostics),
            .truncated = outcome.value.truncated};
}

auto scroll_speed_transition_spans(const scroll_speed_index_t& index, const timing_index_t& timing,
                                   scroll_speed_transition_spans_options_t options)
    -> scroll_speed_transition_spans_result_t {
    return scroll_speed_transition_spans_result_t::from(
        scroll_speed_transition_spans_t::from(index, timing, options));
}

auto timing_arithmetic::speed_value(const speed_curve_segment_t& segment, signed_rational_t row,
    signed_rational_t seconds, std::uint64_t divisions) -> std::optional<signed_rational_t> {
    return speed_segment_value(segment, row, seconds, divisions);
}

} // namespace wormedit
