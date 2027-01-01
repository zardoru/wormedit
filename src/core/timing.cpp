#include <wormedit/core/rational.h>
#include "../core/checked_math.h"
#include <wormedit/core/timing.h>

#include "timing_internal.h"
#include "wide_int.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>

namespace wormedit {

using checked_math::checked_multiply;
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

namespace timing_detail {

auto compare_positive_fractions(std::uint64_t left_numerator, std::uint64_t left_denominator,
                                std::uint64_t right_numerator, std::uint64_t right_denominator)
    -> int {
    auto reversed = false;
    while (true) {
        const auto left_whole = left_numerator / left_denominator;
        const auto right_whole = right_numerator / right_denominator;
        if (left_whole != right_whole) {
            const auto comparison = left_whole < right_whole ? -1 : 1;
            return reversed ? -comparison : comparison;
        }
        const auto left_remainder = left_numerator % left_denominator;
        const auto right_remainder = right_numerator % right_denominator;
        if (left_remainder == 0 || right_remainder == 0) {
            if (left_remainder == right_remainder) {
                return 0;
            }
            const auto comparison = left_remainder == 0 ? -1 : 1;
            return reversed ? -comparison : comparison;
        }
        left_numerator = left_denominator;
        left_denominator = left_remainder;
        right_numerator = right_denominator;
        right_denominator = right_remainder;
        reversed = !reversed;
    }
}

auto compare_row_to_integer(signed_rational_t row, std::uint64_t integer) -> std::optional<int> {
    const auto value = try_normalize(row);
    if (!value) {
        return std::nullopt;
    }
    if (value->numerator < 0) {
        return -1;
    }
    return compare_positive_fractions(magnitude(value->numerator), value->denominator, integer, 1);
}

auto error(timing_error_code_t code, std::string message, std::optional<object_id_t> object)
    -> timing_diagnostic_t {
    return {.severity = diagnostic_severity_t::error,
            .code = code,
            .message = std::move(message),
            .object = object};
}

auto warning(timing_error_code_t code, std::string message,
             std::optional<object_id_t> object) -> timing_diagnostic_t {
    return {.severity = diagnostic_severity_t::warning,
            .code = code,
            .message = std::move(message),
            .object = object};
}

void fingerprint_mix(std::uint64_t& fingerprint, std::uint64_t value) {
    // A deterministic non-cryptographic fingerprint used only as a stale-cache guard.
    fingerprint ^= value + 0x9e3779b97f4a7c15ULL + (fingerprint << 6U) + (fingerprint >> 2U);
}

void fingerprint_position(std::uint64_t& fingerprint, local_position_t position) {
    fingerprint_mix(fingerprint, position.measure.value);
    fingerprint_mix(fingerprint, position.row);
}

auto timing_fingerprint(const chart_document_t& chart) -> std::uint64_t {
    auto fingerprint = std::uint64_t{0x574f524d54494d45ULL};
    fingerprint_mix(fingerprint, static_cast<std::uint64_t>(chart.source_family));
    fingerprint_mix(fingerprint, chart.divisions_per_standard_measure);
    fingerprint_mix(fingerprint, magnitude(chart.beat_zero_audio_offset_seconds.numerator));
    fingerprint_mix(fingerprint, chart.beat_zero_audio_offset_seconds.numerator < 0);
    fingerprint_mix(fingerprint, chart.beat_zero_audio_offset_seconds.denominator);
    for (const auto& measure : chart.measures) {
        fingerprint_mix(fingerprint, measure.id.value);
        fingerprint_mix(fingerprint, measure.definition.length.numerator);
        fingerprint_mix(fingerprint, measure.definition.length.denominator);
        fingerprint_mix(fingerprint, measure.definition.meter.has_value());
        if (measure.definition.meter) {
            fingerprint_mix(fingerprint, measure.definition.meter->numerator);
            fingerprint_mix(fingerprint, measure.definition.meter->denominator);
        }
    }
    for (const auto& bpm : chart.bpms) {
        fingerprint_mix(fingerprint, bpm.id.value);
        fingerprint_position(fingerprint, bpm.position);
        fingerprint_mix(fingerprint, magnitude(bpm.beats_per_minute.numerator));
        fingerprint_mix(fingerprint, bpm.beats_per_minute.numerator < 0);
        fingerprint_mix(fingerprint, bpm.beats_per_minute.denominator);
        fingerprint_mix(fingerprint, bpm.provenance.source_order);
    }
    for (const auto& pause : chart.pauses) {
        fingerprint_mix(fingerprint, pause.id.value);
        fingerprint_position(fingerprint, pause.position);
        fingerprint_mix(fingerprint, static_cast<std::uint64_t>(pause.kind));
        fingerprint_mix(fingerprint, magnitude(pause.duration.numerator));
        fingerprint_mix(fingerprint, pause.duration.numerator < 0);
        fingerprint_mix(fingerprint, pause.duration.denominator);
        fingerprint_mix(fingerprint, static_cast<std::uint64_t>(pause.source_unit));
        fingerprint_mix(fingerprint, pause.provenance.source_order);
    }
    for (const auto& warp : chart.warps) {
        fingerprint_mix(fingerprint, warp.id.value);
        fingerprint_position(fingerprint, warp.span.begin);
        fingerprint_position(fingerprint, warp.span.end);
        fingerprint_mix(fingerprint, static_cast<std::uint64_t>(warp.source_encoding));
        fingerprint_mix(fingerprint, warp.provenance.source_order);
    }
    return fingerprint;
}

} // namespace timing_detail

namespace {

constexpr auto maximum_i64_magnitude =
    static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
constexpr auto minimum_i64_magnitude = maximum_i64_magnitude + 1;

auto compare_exact(signed_rational_t left, signed_rational_t right) -> std::optional<int> {
    const auto left_normal = try_normalize(left);
    const auto right_normal = try_normalize(right);
    if (!left_normal || !right_normal) {
        return std::nullopt;
    }
    const bool left_negative = left_normal->numerator < 0;
    const bool right_negative = right_normal->numerator < 0;
    if (left_negative != right_negative) {
        return left_negative ? -1 : 1;
    }
    auto comparison =
        compare_positive_fractions(magnitude(left_normal->numerator), left_normal->denominator,
                                   magnitude(right_normal->numerator), right_normal->denominator);
    if (left_negative) {
        comparison = -comparison;
    }
    return comparison;
}

auto signed_from_magnitude(std::uint64_t value, bool negative) -> std::optional<signed_rational_t> {
    const auto limit = negative ? minimum_i64_magnitude : maximum_i64_magnitude;
    if (value > limit) {
        return std::nullopt;
    }
    if (negative && value == minimum_i64_magnitude) {
        return signed_rational_t{std::numeric_limits<std::int64_t>::min(), 1};
    }
    const auto signed_value = static_cast<std::int64_t>(value);
    return signed_rational_t{negative ? -signed_value : signed_value, 1};
}

auto multiply_exact(signed_rational_t left, signed_rational_t right)
    -> std::optional<signed_rational_t> {
    const auto left_normal = try_normalize(left);
    const auto right_normal = try_normalize(right);
    if (!left_normal || !right_normal) {
        return std::nullopt;
    }
    if (left_normal->numerator == 0 || right_normal->numerator == 0) {
        return signed_rational_t{};
    }

    auto left_numerator = magnitude(left_normal->numerator);
    auto right_numerator = magnitude(right_normal->numerator);
    auto left_denominator = left_normal->denominator;
    auto right_denominator = right_normal->denominator;
    auto divisor = std::gcd(left_numerator, right_denominator);
    left_numerator /= divisor;
    right_denominator /= divisor;
    divisor = std::gcd(right_numerator, left_denominator);
    right_numerator /= divisor;
    left_denominator /= divisor;

    const auto numerator = checked_multiply(left_numerator, right_numerator);
    const auto denominator = checked_multiply(left_denominator, right_denominator);
    const bool negative = (left_normal->numerator < 0) != (right_normal->numerator < 0);
    if (!numerator || !denominator ||
        *numerator > (negative ? minimum_i64_magnitude : maximum_i64_magnitude)) {
        return std::nullopt;
    }
    auto result = signed_from_magnitude(*numerator, negative);
    if (!result) {
        return std::nullopt;
    }
    result->denominator = *denominator;
    return try_normalize(*result);
}

auto interpolate_exact(signed_rational_t begin, signed_rational_t end, signed_rational_t progress)
    -> std::optional<signed_rational_t> {
    const auto difference = subtract_exact(end, begin);
    const auto scaled = difference ? multiply_exact(*difference, progress) : std::nullopt;
    return scaled ? add_exact(begin, *scaled) : std::nullopt;
}

auto seconds_inside_exact_segment(const timing_segment_t& segment, signed_rational_t row)
    -> timing_query_result_t {
    if (segment.warped) {
        return {.seconds = segment.begin_seconds, .inside_warp = true};
    }
    const auto offset = subtract_exact(row, {static_cast<std::int64_t>(segment.begin_row), 1});
    const auto width = segment.end_row - segment.begin_row;
    if (!offset || offset->numerator < 0 || width == 0) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "scroll/speed row interpolation exceeds exact bounds")};
    }
    const auto progress =
        positive_fraction({magnitude(offset->numerator)}, {offset->denominator, width});
    const auto duration = subtract_exact(segment.end_seconds, segment.begin_seconds);
    const auto delta = duration && progress ? multiply_exact(*duration, *progress) : std::nullopt;
    const auto seconds = delta ? add_exact(segment.begin_seconds, *delta) : std::nullopt;
    if (!seconds) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "scroll/speed time interpolation exceeds exact bounds")};
    }
    return {.seconds = *seconds};
}

auto seconds_inside_bounded_segment(const timing_segment_t& segment, signed_rational_t row)
    -> timing_query_result_t {
    if (segment.warped) {
        return {.seconds = segment.begin_seconds, .inside_warp = true};
    }
    const auto offset = subtract_exact(row, {static_cast<std::int64_t>(segment.begin_row), 1});
    const auto width = segment.end_row - segment.begin_row;
    const auto begin = timing_arithmetic::clock_ticks(segment.begin_seconds);
    const auto end = timing_arithmetic::clock_ticks(segment.end_seconds);
    if (!offset || offset->numerator < 0 || width == 0 || !begin || !end) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "bounded timing row interpolation exceeds its range")};
    }
    const auto seconds = timing_arithmetic::interpolate_clock(*begin, *end, *offset, width);
    if (!seconds) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "bounded timing interpolation exceeds its range")};
    }
    return {.seconds = *seconds};
}

auto seconds_inside_segment(const timing_index_t& timing, const timing_segment_t& segment,
                            signed_rational_t row) -> timing_query_result_t {
    if (timing.bounded_clock) return seconds_inside_bounded_segment(segment, row);
    // Whole rows fit exact arithmetic here, but an unreduced fraction (a cursor between grid rows)
    // can overflow it on large tempo and offset denominators; the bounded clock still places it.
    auto exact = seconds_inside_exact_segment(segment, row);
    return exact ? exact : seconds_inside_bounded_segment(segment, row);
}

} // namespace

auto timing_detail::timing_seconds_at_row(const timing_index_t& timing, signed_rational_t absolute_row,
                           timing_boundary_side_t side) -> timing_query_result_t {
    const auto row = try_normalize(absolute_row);
    if (!row) {
        return {.error = error(timing_error_code_t::invalid_document,
                               "scroll/speed query requires a valid rational row")};
    }
    if (row->numerator < 0 || timing.rows.empty() || timing.divisions_per_standard_measure == 0 ||
        timing.segments.size() + 1 != timing.rows.size() || timing.rows.front().absolute_row != 0 ||
        timing.rows.back().absolute_row != timing.total_rows) {
        return {.error = error(timing_error_code_t::position_out_of_range,
                               "scroll/speed query lies outside a complete timing index")};
    }
    const auto final_comparison = compare_row_to_integer(*row, timing.total_rows);
    if (!final_comparison || *final_comparison > 0) {
        return {.error = error(timing_error_code_t::position_out_of_range,
                               "scroll/speed query lies outside chart geometry")};
    }

    const auto boundary =
        std::lower_bound(timing.rows.begin(), timing.rows.end(), *row,
                         [](const timing_row_state_t& candidate, signed_rational_t query) {
                             const auto comparison =
                                 compare_row_to_integer(query, candidate.absolute_row);
                             return comparison && *comparison > 0;
                         });
    if (boundary != timing.rows.end()) {
        const auto comparison = compare_row_to_integer(*row, boundary->absolute_row);
        if (comparison && *comparison == 0) {
            const auto seconds =
                side == timing_boundary_side_t::before_delays ? boundary->before_delays_seconds
                : side == timing_boundary_side_t::after_stops ? boundary->after_stops_seconds
                                                              : boundary->event_seconds;
            return {.seconds = seconds, .inside_warp = boundary->inside_warp};
        }
    }

    const auto after_segment =
        std::upper_bound(timing.segments.begin(), timing.segments.end(), *row,
                         [](signed_rational_t query, const timing_segment_t& segment) {
                             const auto comparison =
                                 compare_row_to_integer(query, segment.begin_row);
                             return comparison && *comparison < 0;
                         });
    if (after_segment == timing.segments.begin()) {
        return {.error = error(timing_error_code_t::position_out_of_range,
                               "scroll/speed query has no containing timing segment")};
    }
    const auto& segment = *std::prev(after_segment);
    const auto end_comparison = compare_row_to_integer(*row, segment.end_row);
    if (!end_comparison || *end_comparison >= 0 || segment.begin_row > maximum_i64_magnitude) {
        return {.error = error(timing_error_code_t::position_out_of_range,
                               "scroll/speed query has no containing timing segment")};
    }
    return seconds_inside_segment(timing, segment, *row);
}

namespace {

auto row_duration(std::uint64_t rows, std::uint64_t resolution, signed_rational_t bpm)
    -> std::optional<signed_rational_t> {
    if (!bpm_event_t::is_valid_tempo(bpm) || resolution == 0) {
        return std::nullopt;
    }
    const auto duration =
        positive_fraction({rows, 240, bpm.denominator}, {resolution, magnitude(bpm.numerator)});
    if (!duration || bpm.numerator > 0) return duration;
    return signed_rational_t{-duration->numerator, duration->denominator};
}

// A pause waits, so it takes the tempo's magnitude: a negative BPM cannot shorten the song.
auto pause_duration(const pause_event_t& pause, signed_rational_t bpm)
    -> std::optional<signed_rational_t> {
    if (pause.duration.numerator < 0 || pause.duration.denominator == 0 ||
        !bpm_event_t::is_valid_tempo(bpm)) {
        return std::nullopt;
    }
    const auto duration = static_cast<std::uint64_t>(pause.duration.numerator);
    switch (pause.source_unit) {
    case pause_unit_t::seconds:
        return try_normalize(pause.duration);
    case pause_unit_t::milliseconds:
        return positive_fraction({duration}, {pause.duration.denominator, 1'000});
    case pause_unit_t::beats:
        return positive_fraction(
            {duration, 60, bpm.denominator},
            {pause.duration.denominator, magnitude(bpm.numerator)});
    case pause_unit_t::bms_stop_ticks:
        // One BMS STOP tick is 1/192 of a whole note, or 1/48 quarter beat.
        return positive_fraction(
            {duration, 5, bpm.denominator},
            {pause.duration.denominator, 4, magnitude(bpm.numerator)});
    }
    return std::nullopt;
}

struct positioned_bpm_t {
    std::uint64_t row{};
    const bpm_event_t* event{};
    std::size_t insertion_order{};
};

struct positioned_pause_t {
    std::uint64_t row{};
    const pause_event_t* event{};
    std::size_t insertion_order{};
};

auto order_key(const source_provenance_t& provenance, std::size_t insertion_order,
               object_id_t object) {
    return std::tuple{provenance.source_order, insertion_order, object.value};
}

struct timing_build_context_t {
    const chart_document_t& chart;
    const measure_index_t& measures;
    const timing_build_options_t& options;
    std::vector<timing_diagnostic_t>& diagnostics;
    std::set<std::uint64_t> boundaries;
    std::vector<positioned_bpm_t> bpms;
    std::vector<positioned_pause_t> pauses;
    std::map<std::uint64_t, std::pair<std::size_t, std::size_t>> warp_edges;
};

auto insert_timing_boundary(timing_build_context_t& context, std::uint64_t row) -> bool {
    context.boundaries.insert(row);
    if (context.boundaries.size() <= context.options.maximum_boundaries) {
        return true;
    }
    context.diagnostics.push_back(error(timing_error_code_t::capacity_exceeded,
                                        "timing boundary count exceeds the configured cap"));
    return false;
}

auto collect_timing_bpms(timing_build_context_t& context) -> bool {
    context.bpms.reserve(context.chart.bpms.size());
    for (std::size_t order = 0; order < context.chart.bpms.size(); ++order) {
        const auto& bpm = context.chart.bpms[order];
        const auto row = context.measures.row_of(bpm.position);
        if (!row) {
            context.diagnostics.push_back(error(timing_error_code_t::position_out_of_range,
                                                "BPM position is outside chart geometry", bpm.id));
            continue;
        }
        if (!bpm_event_t::is_valid_tempo(bpm.beats_per_minute)) {
            context.diagnostics.push_back(
                error(timing_error_code_t::invalid_bpm, "BPM must be a nonzero rational", bpm.id));
            continue;
        }
        if (!insert_timing_boundary(context, *row)) {
            return false;
        }
        context.bpms.push_back({*row, &bpm, order});
    }
    std::ranges::stable_sort(context.bpms, [](const auto& left, const auto& right) {
        return std::tuple{left.row,
                          order_key(left.event->provenance, left.insertion_order, left.event->id)} <
               std::tuple{right.row, order_key(right.event->provenance, right.insertion_order,
                                               right.event->id)};
    });
    if (context.bpms.empty() || context.bpms.front().row != 0) {
        context.diagnostics.push_back(error(timing_error_code_t::missing_initial_bpm,
                                            "timing requires a BPM at chart row zero"));
    }
    return true;
}

auto collect_timing_pauses(timing_build_context_t& context) -> bool {
    context.pauses.reserve(context.chart.pauses.size());
    for (std::size_t order = 0; order < context.chart.pauses.size(); ++order) {
        const auto& pause = context.chart.pauses[order];
        const auto row = context.measures.row_of(pause.position);
        if (!row) {
            context.diagnostics.push_back(error(timing_error_code_t::position_out_of_range,
                                                "pause position is outside chart geometry",
                                                pause.id));
            continue;
        }
        if (pause.duration.numerator < 0 || pause.duration.denominator == 0) {
            context.diagnostics.push_back(error(timing_error_code_t::invalid_pause,
                                                "pause duration must be a nonnegative rational",
                                                pause.id));
            continue;
        }
        if (!insert_timing_boundary(context, *row)) {
            return false;
        }
        context.pauses.push_back({*row, &pause, order});
    }
    std::ranges::stable_sort(context.pauses, [](const auto& left, const auto& right) {
        return std::tuple{left.row,
                          order_key(left.event->provenance, left.insertion_order, left.event->id)} <
               std::tuple{right.row, order_key(right.event->provenance, right.insertion_order,
                                               right.event->id)};
    });
    return true;
}

auto collect_timing_warps(timing_build_context_t& context) -> bool {
    for (const auto& warp : context.chart.warps) {
        const auto begin = context.measures.row_of(warp.span.begin);
        const auto end = context.measures.row_of(warp.span.end);
        if (!begin || !end || *end <= *begin) {
            context.diagnostics.push_back(error(timing_error_code_t::invalid_warp,
                                                "warp must be a positive in-chart musical interval",
                                                warp.id));
            continue;
        }
        if (!insert_timing_boundary(context, *begin) || !insert_timing_boundary(context, *end)) {
            return false;
        }
        ++context.warp_edges[*begin].first;
        ++context.warp_edges[*end].second;
    }
    return true;
}

struct timing_compile_context_t {
    timing_build_context_t& source;
    timing_index_t& index;
    std::vector<std::uint64_t> boundaries;
    signed_rational_t current_time;
    signed_rational_t current_bpm{};
    std::size_t bpm_cursor{};
    std::size_t pause_cursor{};
    std::size_t active_warps{};
    bool bounded_clock{};
    std::size_t bounded_clock_roundings{};
    std::size_t maximum_bounded_clock_roundings{};
    bool accumulation_overflow{};
};

auto accumulate_timing_interval(timing_compile_context_t& context, signed_rational_t duration,
                                std::string message,
                                std::optional<object_id_t> object = std::nullopt) -> bool {
    if (!context.bounded_clock) {
        const auto added = add_exact(context.current_time, duration);
        if (added) {
            context.current_time = *added;
            return true;
        }
        context.accumulation_overflow = true;
    } else {
        if (context.bounded_clock_roundings >= context.maximum_bounded_clock_roundings) {
            context.source.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                "bounded timing clock exceeds its configured rounding limit", object));
            return false;
        }
        const auto interval_ticks = timing_arithmetic::clock_ticks(duration);
        const auto current_ticks = timing_arithmetic::clock_ticks(context.current_time);
        if (!interval_ticks || !current_ticks || (duration.numerator != 0 && *interval_ticks == 0)) {
            context.source.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                "bounded timing interval is outside the clock's precision or range", object));
            return false;
        }
        const auto advanced = *interval_ticks < 0
            ? timing_arithmetic::retreat_ticks(*current_ticks, magnitude(*interval_ticks))
            : timing_arithmetic::advance_ticks(*current_ticks, magnitude(*interval_ticks));
        if (!advanced) {
            context.source.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                "bounded timing clock exceeds its signed tick range", object));
            return false;
        }
        context.current_time = timing_arithmetic::clock_value(*advanced);
        ++context.bounded_clock_roundings;
        return true;
    }
    context.source.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                                               std::move(message), object));
    return false;
}

auto apply_timing_pause(timing_compile_context_t& context, const pause_event_t& pause,
                        const char* description) -> bool {
    const auto duration = pause_duration(pause, context.current_bpm);
    if (!duration) {
        context.source.diagnostics.push_back(
            error(timing_error_code_t::arithmetic_overflow,
                  std::string(description) + " conversion exceeds exact timing bounds", pause.id));
        return false;
    }
    if (context.active_warps != 0 && duration->numerator != 0) {
        context.source.diagnostics.push_back(warning(
            timing_error_code_t::invalid_warp,
            std::string(description) + " inside a warp is suppressed by the canonical timing map",
            pause.id));
        return true;
    }
    return accumulate_timing_interval(
        context, *duration,
        std::string(description) + " accumulation exceeds exact timing bounds", pause.id);
}

auto advance_timing_boundary(timing_compile_context_t& context, std::uint64_t row) -> bool {
    if (const auto edge = context.source.warp_edges.find(row);
        edge != context.source.warp_edges.end()) {
        if (edge->second.second > context.active_warps) {
            context.source.diagnostics.push_back(
                error(timing_error_code_t::invalid_warp, "warp edge accounting is inconsistent"));
            return false;
        }
        context.active_warps -= edge->second.second;
        context.active_warps += edge->second.first;
    }
    while (context.bpm_cursor < context.source.bpms.size() &&
           context.source.bpms[context.bpm_cursor].row == row) {
        context.current_bpm =
            *try_normalize(context.source.bpms[context.bpm_cursor].event->beats_per_minute);
        ++context.bpm_cursor;
    }
    if (context.current_bpm.numerator == 0) {
        context.source.diagnostics.push_back(
            error(timing_error_code_t::missing_initial_bpm,
                  "no effective BPM exists at this timing boundary"));
        return false;
    }
    return true;
}

auto append_timing_row(timing_compile_context_t& context, std::uint64_t row) -> bool {
    if (!advance_timing_boundary(context, row)) {
        return false;
    }
    const auto row_pause_begin = context.pause_cursor;
    while (context.pause_cursor < context.source.pauses.size() &&
           context.source.pauses[context.pause_cursor].row == row) {
        ++context.pause_cursor;
    }
    const auto before_delays = context.current_time;
    for (auto index = row_pause_begin; index < context.pause_cursor; ++index) {
        if (context.source.pauses[index].event->kind == pause_kind_t::delay &&
            !apply_timing_pause(context, *context.source.pauses[index].event, "delay")) {
            return false;
        }
    }
    const auto event_time = context.current_time;
    for (auto index = row_pause_begin; index < context.pause_cursor; ++index) {
        if (context.source.pauses[index].event->kind == pause_kind_t::stop &&
            !apply_timing_pause(context, *context.source.pauses[index].event, "stop")) {
            return false;
        }
    }
    context.index.rows.push_back({.absolute_row = row,
                                  .before_delays_seconds = before_delays,
                                  .event_seconds = event_time,
                                  .after_stops_seconds = context.current_time,
                                  .effective_bpm = context.current_bpm,
                                  .inside_warp = context.active_warps != 0});
    return true;
}

auto append_timing_segment(timing_compile_context_t& context, std::uint64_t row,
                           std::uint64_t next_row) -> bool {
    auto segment_end = context.current_time;
    if (context.active_warps == 0) {
        const auto duration =
            row_duration(next_row - row, context.source.chart.divisions_per_standard_measure,
                         context.current_bpm);
        if (!duration) {
            context.source.diagnostics.push_back(
                error(timing_error_code_t::arithmetic_overflow,
                      "BPM segment exceeds exact timing arithmetic bounds"));
            return false;
        }
        const auto before_segment = context.current_time;
        if (!accumulate_timing_interval(
                context, *duration, "timing segment accumulation exceeds exact arithmetic bounds"))
            return false;
        segment_end = context.current_time;
        context.index.segments.push_back({.begin_row = row,
                                          .end_row = next_row,
                                          .begin_seconds = before_segment,
                                          .end_seconds = segment_end,
                                          .effective_bpm = context.current_bpm,
                                          .warped = false});
        return true;
    }
    context.index.segments.push_back({.begin_row = row,
                                      .end_row = next_row,
                                      .begin_seconds = context.current_time,
                                      .end_seconds = segment_end,
                                      .effective_bpm = context.current_bpm,
                                      .warped = context.active_warps != 0});
    context.current_time = segment_end;
    return true;
}

auto compile_timing_rows(timing_compile_context_t& context) -> bool {
    for (std::size_t boundary_index = 0; boundary_index < context.boundaries.size();
         ++boundary_index) {
        const auto row = context.boundaries[boundary_index];
        if (!append_timing_row(context, row)) {
            return false;
        }
        if (boundary_index + 1 == context.boundaries.size()) {
            continue;
        }
        if (!append_timing_segment(context, row, context.boundaries[boundary_index + 1])) {
            return false;
        }
    }
    return true;
}

// Lists the latest time reached up to each row, for a chart whose time runs backwards somewhere.
auto latest_departures_of(const std::vector<timing_row_state_t>& rows) -> std::vector<signed_rational_t> {
    std::vector<signed_rational_t> latest;
    latest.reserve(rows.size());
    for (const auto& row : rows) {
        const auto passed = latest.empty() ? std::nullopt
                                           : compare_exact(row.after_stops_seconds, latest.back());
        latest.push_back(passed && *passed < 0 ? latest.back() : row.after_stops_seconds);
    }
    return latest;
}

struct timing_compile_attempt_t {
    std::optional<timing_index_t> index;
    bool accumulation_overflow{};
};

auto compile_timing_attempt(timing_build_context_t& source, signed_rational_t offset,
                            bool bounded_clock, std::size_t maximum_roundings)
    -> timing_compile_attempt_t {
    timing_index_t index{.divisions_per_standard_measure = source.chart.divisions_per_standard_measure,
                         .total_rows = source.measures.total_rows,
                         .source_fingerprint = timing_fingerprint(source.chart),
                         .discontinuity_profile = resolve_timing_discontinuity_profile(
                             source.chart.source_family, source.options.discontinuity_profile),
                         .bounded_clock = bounded_clock};
    const auto& boundary_set = source.boundaries;
    index.rows.reserve(boundary_set.size());
    index.segments.reserve(boundary_set.size() - 1);
    auto current_time = offset;
    auto roundings = std::size_t{};
    if (bounded_clock) {
        if (source.measures.total_rows > timing_arithmetic::positive_limit /
                                             timing_arithmetic::row_quantum) {
            source.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                "chart rows exceed the bounded clock's nanorow range"));
            return {};
        }
        const auto ticks = timing_arithmetic::clock_ticks(offset);
        if (!ticks || maximum_roundings == 0) {
            source.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                maximum_roundings == 0 ? "bounded timing clock rounding limit is zero"
                                       : "beat-zero offset exceeds the bounded clock range"));
            return {};
        }
        current_time = timing_arithmetic::clock_value(*ticks);
        roundings = 1;
    }
    auto compilation = timing_compile_context_t{
        source, index, std::vector<std::uint64_t>(boundary_set.begin(), boundary_set.end()),
        current_time, {}, 0, 0, 0, bounded_clock, roundings, maximum_roundings, false};
    if (!compile_timing_rows(compilation)) {
        return {.accumulation_overflow = compilation.accumulation_overflow};
    }
    index.bounded_clock_roundings = compilation.bounded_clock_roundings;
    if (std::ranges::any_of(source.bpms, [](const auto& bpm) {
            return bpm.event->beats_per_minute.numerator < 0;
        }))
        index.latest_departures = latest_departures_of(index.rows);
    return {.index = std::move(index)};
}

auto compile_timing_with_policy(timing_build_context_t& source, signed_rational_t offset,
                                bool allow_bounded_clock, std::size_t maximum_roundings)
    -> std::optional<timing_index_t> {
    const auto diagnostics_begin = source.diagnostics.size();
    auto exact = compile_timing_attempt(source, offset, false, maximum_roundings);
    if (exact.index) return std::move(exact.index);
    if (!allow_bounded_clock || !exact.accumulation_overflow) return std::nullopt;
    source.diagnostics.erase(source.diagnostics.begin() +
                                 static_cast<std::ptrdiff_t>(diagnostics_begin),
                             source.diagnostics.end());
    auto bounded = compile_timing_attempt(source, offset, true, maximum_roundings);
    if (!bounded.index) return std::nullopt;
    source.diagnostics.push_back(warning(
        timing_error_code_t::arithmetic_overflow,
        "Exact timing accumulation overflowed; using a bounded derived clock rounded to "
        "1e-12 seconds at " + std::to_string(bounded.index->bounded_clock_roundings) +
        " boundaries/intervals."));
    return std::move(bounded.index);
}

} // namespace

auto timing_query_result_t::into_outcome() && -> timing_coordinate_outcome_t {
    return timing_query_value_t<signed_rational_t, timing_coordinate_metadata_t>::from(
        std::move(seconds), {.inside_warp = inside_warp, .diagnostic = std::move(error)});
}

auto timing_position_query_result_t::into_outcome() && -> timing_coordinate_outcome_t {
    return timing_query_value_t<signed_rational_t, timing_coordinate_metadata_t>::from(
        std::move(absolute_row), {.inside_warp = inside_warp, .diagnostic = std::move(error)});
}

namespace {

auto build_timing(const chart_document_t& chart, timing_build_options_t options,
                  const result_t<measure_index_t, diagnostic_list_t>& built_measures)
    -> timing_build_outcome_t {
    timing_build_outcome_t result{};
    if (!built_measures) {
        result.diagnostics.push_back(
            error(timing_error_code_t::invalid_document, "chart measure geometry is invalid"));
        return result;
    }
    const auto& measures = *built_measures;
    if (chart.divisions_per_standard_measure == 0 || measures.total_rows == 0) {
        result.diagnostics.push_back(error(timing_error_code_t::invalid_document,
                                           "timing requires a nonempty positive-resolution chart"));
        return result;
    }
    if (options.maximum_boundaries == 0) {
        result.diagnostics.push_back(
            error(timing_error_code_t::capacity_exceeded, "timing boundary capacity is zero"));
        return result;
    }
    if (chart.bpms.size() > options.maximum_timing_events ||
        chart.pauses.size() > options.maximum_timing_events - chart.bpms.size() ||
        chart.warps.size() >
            options.maximum_timing_events - chart.bpms.size() - chart.pauses.size()) {
        result.diagnostics.push_back(error(timing_error_code_t::capacity_exceeded,
                                           "timing event count exceeds the configured cap"));
        return result;
    }
    const auto offset = try_normalize(chart.beat_zero_audio_offset_seconds);
    if (!offset) {
        result.diagnostics.push_back(error(timing_error_code_t::invalid_document,
                                           "beat-zero audio offset is not a valid rational"));
        return result;
    }

    timing_build_context_t work{.chart = chart, .measures = measures, .options = options,
                                .diagnostics = result.diagnostics, .boundaries = {0, measures.total_rows}};
    if (work.boundaries.size() > options.maximum_boundaries) {
        result.diagnostics.push_back(error(timing_error_code_t::capacity_exceeded,
                                           "timing boundary count exceeds the configured cap"));
        return result;
    }
    if (!collect_timing_bpms(work) || !collect_timing_pauses(work) || !collect_timing_warps(work)) {
        return result;
    }
    if (has_errors(result.diagnostics)) {
        return result;
    }

    auto index = compile_timing_with_policy(work, *offset, options.allow_bounded_clock,
                                            std::min(options.maximum_bounded_clock_roundings,
                                                     std::size_t{300'001}));
    if (!index) {
        return result;
    }

    result.value = std::move(*index);
    return result;
}

} // namespace

auto timing_index_t::from(const chart_document_t& chart, timing_build_options_t options)
    -> timing_build_outcome_t {
    if (options.discontinuity_profile &&
        !is_valid_timing_discontinuity_profile(*options.discontinuity_profile)) {
        return {.diagnostics = {error(timing_error_code_t::invalid_document,
                                     "timing discontinuity profile is not recognized")}};
    }
    return build_timing(chart, options, measure_index_t::from(chart));
}

auto chart_indices_t::from(const chart_document_t& chart) -> chart_indices_t {
    auto measures = measure_index_t::from(chart);
    auto timing = build_timing(chart, {}, measures);
    return {.measures = std::move(measures), .timing = std::move(timing)};
}

namespace {

auto timing_at_bounded_integer_row(const timing_index_t& index, std::uint64_t absolute_row,
                                  timing_boundary_side_t side) -> timing_query_result_t {
    if (absolute_row > index.total_rows || index.rows.empty()) {
        return {.error = error(timing_error_code_t::position_out_of_range,
                               "timing query lies outside chart geometry")};
    }
    if (absolute_row > maximum_i64_magnitude) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "bounded timing row exceeds signed position bounds")};
    }
    return timing_seconds_at_row(index, {static_cast<std::int64_t>(absolute_row), 1}, side);
}

auto timing_at_exact_integer_row(const timing_index_t& index, std::uint64_t absolute_row,
                                timing_boundary_side_t side) -> timing_query_result_t {
    if (absolute_row > index.total_rows || index.rows.empty()) {
        return {.error = error(timing_error_code_t::position_out_of_range,
                               "timing query lies outside chart geometry")};
    }
    const auto exact =
        std::ranges::lower_bound(index.rows, absolute_row, {}, &timing_row_state_t::absolute_row);
    if (exact != index.rows.end() && exact->absolute_row == absolute_row) {
        const auto seconds =
            side == timing_boundary_side_t::before_delays ? exact->before_delays_seconds
            : side == timing_boundary_side_t::after_stops ? exact->after_stops_seconds
                                                          : exact->event_seconds;
        return {.seconds = seconds, .inside_warp = exact->inside_warp};
    }
    const auto segment =
        std::ranges::upper_bound(index.segments, absolute_row, {}, &timing_segment_t::begin_row);
    if (segment == index.segments.begin()) {
        return {.error = error(timing_error_code_t::position_out_of_range,
                               "timing query has no containing segment")};
    }
    const auto& containing = *std::prev(segment);
    if (absolute_row >= containing.end_row) {
        return {.error = error(timing_error_code_t::position_out_of_range,
                               "timing query has no containing segment")};
    }
    if (containing.warped) {
        return {.seconds = containing.begin_seconds, .inside_warp = true};
    }
    const auto duration =
        row_duration(absolute_row - containing.begin_row, index.divisions_per_standard_measure,
                     containing.effective_bpm);
    const auto seconds = duration ? add_exact(containing.begin_seconds, *duration) : std::nullopt;
    if (!seconds) {
        // The segment's ends fit exact arithmetic, but a row between them may not.
        return timing_at_bounded_integer_row(index, absolute_row, side);
    }
    return {.seconds = *seconds};
}

} // namespace

auto timing_index_t::query_seconds(std::uint64_t absolute_row, timing_boundary_side_t side) const
    -> timing_coordinate_outcome_t {
    return (bounded_clock ? timing_at_bounded_integer_row(*this, absolute_row, side)
                          : timing_at_exact_integer_row(*this, absolute_row, side)).into_outcome();
}

auto timing_index_t::query_seconds(exact_chart_row_t absolute_row, timing_boundary_side_t side) const
    -> timing_coordinate_outcome_t {
    const auto& index = *this;
    if (absolute_row.fractional_rows.numerator == 0 &&
        absolute_row.fractional_rows.denominator != 0) {
        return query_seconds(absolute_row.whole_rows, side);
    }
    if (absolute_row.whole_rows > maximum_i64_magnitude ||
        absolute_row.fractional_rows.numerator > maximum_i64_magnitude ||
        absolute_row.fractional_rows.denominator == 0 ||
        absolute_row.fractional_rows.numerator >= absolute_row.fractional_rows.denominator) {
        return std::unexpected(timing_coordinate_metadata_t{.diagnostic = error(timing_error_code_t::position_out_of_range,
                               "fractional timing row lies outside chart geometry")});
    }
    const auto row = add_exact({static_cast<std::int64_t>(absolute_row.whole_rows), 1},
                               {static_cast<std::int64_t>(absolute_row.fractional_rows.numerator),
                                absolute_row.fractional_rows.denominator});
    if (!row) {
        return std::unexpected(timing_coordinate_metadata_t{.diagnostic = error(timing_error_code_t::arithmetic_overflow,
                               "fractional timing row exceeds exact arithmetic bounds")});
    }
    return timing_seconds_at_row(index, *row, side).into_outcome();
}

auto timing_query_result_t::from(timing_coordinate_outcome_t&& outcome) -> timing_query_result_t {
    if (outcome) return {.seconds = outcome->value, .inside_warp = outcome->metadata.inside_warp,
                          .error = std::move(outcome->metadata.diagnostic)};
    return {.seconds = std::nullopt, .inside_warp = outcome.error().inside_warp,
            .error = std::move(outcome.error().diagnostic)};
}

auto sample_frame_at_chart_y(const timing_index_t& index, double viewport_scroll_pixels,
                             double pixels_per_standard_measure, double y_pixels,
                             double viewport_height_pixels, std::uint32_t sample_rate)
    -> std::optional<std::uint64_t> {
    if (!std::isfinite(y_pixels) || y_pixels < 0.0 || y_pixels > viewport_height_pixels ||
        !std::isfinite(viewport_height_pixels) || viewport_height_pixels <= 0.0 ||
        !std::isfinite(viewport_scroll_pixels) || !std::isfinite(pixels_per_standard_measure) ||
        pixels_per_standard_measure <= 0.0 || sample_rate == 0 ||
        index.divisions_per_standard_measure == 0) {
        return std::nullopt;
    }
    const auto row = (static_cast<long double>(y_pixels) + viewport_scroll_pixels) *
                     index.divisions_per_standard_measure / pixels_per_standard_measure;
    if (!std::isfinite(row) || row < 0.0L || row > index.total_rows) {
        return std::nullopt;
    }
    constexpr std::uint64_t fractional_scale = 1'000'000;
    auto whole = static_cast<std::uint64_t>(std::floor(row));
    auto fractional = static_cast<std::uint64_t>(
        std::llround((row - static_cast<long double>(whole)) * fractional_scale));
    if (fractional == fractional_scale) {
        ++whole;
        fractional = 0;
    }
    const auto at = index.seconds_at(exact_chart_row_t{whole, {fractional, fractional_scale}});
    const auto frame =
        at ? sample_frame_at(*at.seconds, sample_rate, sample_rounding_t::nearest_ties_to_even)
           : sample_frame_result_t{};
    return frame ? frame.frame : std::nullopt;
}

auto proposed_timing_y_on_fixed_waveform(const timing_index_t& original,
                                         const timing_index_t& proposed,
                                         exact_chart_row_t chart_row, double viewport_scroll_pixels,
                                         double pixels_per_standard_measure)
    -> std::optional<double> {
    if (!std::isfinite(viewport_scroll_pixels) || !std::isfinite(pixels_per_standard_measure) ||
        pixels_per_standard_measure <= 0.0 || original.divisions_per_standard_measure == 0 ||
        chart_row.fractional_rows.denominator == 0) {
        return std::nullopt;
    }
    const auto proposed_time = proposed.seconds_at(chart_row);
    if (!proposed_time)
        return std::nullopt;
    const auto original_time = original.seconds_at(chart_row);
    long double displayed_row{};
    if (original_time && original_time.seconds == proposed_time.seconds) {
        displayed_row =
            chart_row.whole_rows + to_long_double(chart_row.fractional_rows);
    } else {
        const auto position = original.row_at(*proposed_time.seconds,
                                                  {.extrapolate_before_chart = true});
        if (!position || position.absolute_row->denominator == 0)
            return std::nullopt;
        displayed_row = to_long_double(*position.absolute_row);
    }
    const auto y =
        displayed_row * pixels_per_standard_measure / original.divisions_per_standard_measure -
        viewport_scroll_pixels;
    if (!std::isfinite(y) || std::abs(y) > 10000000.0L)
        return std::nullopt;
    return static_cast<double>(y);
}

auto timing_index_t::query_seconds(const measure_index_t& measures, local_position_t position,
                                    timing_boundary_side_t side) const -> timing_coordinate_outcome_t {
    const auto row = measures.row_of(position);
    if (!row) {
        return std::unexpected(timing_coordinate_metadata_t{.diagnostic = error(timing_error_code_t::position_out_of_range,
                               "timing query position is outside chart geometry")});
    }
    return query_seconds(*row, side);
}

namespace {

auto extrapolated_row_before_chart(const timing_index_t& index, signed_rational_t query)
    -> timing_position_query_result_t {
    const auto elapsed = subtract_exact(query, index.rows.front().before_delays_seconds);
    const auto bpm = try_normalize(index.rows.front().effective_bpm);
    const auto row_magnitude =
        elapsed && elapsed->numerator < 0 && bpm && bpm->numerator != 0
            ? positive_fraction({magnitude(elapsed->numerator), magnitude(bpm->numerator),
                                 index.divisions_per_standard_measure},
                                {elapsed->denominator, bpm->denominator, 240})
            : std::nullopt;
    if (!row_magnitude || row_magnitude->numerator <= 0) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "pre-zero inverse timing extrapolation exceeds exact bounds")};
    }
    return {.absolute_row =
                signed_rational_t{-row_magnitude->numerator, row_magnitude->denominator}};
}

auto extrapolated_row_before_bounded_clock(const timing_index_t& index,
                                           signed_rational_t query)
    -> timing_position_query_result_t {
    const auto query_ticks = timing_arithmetic::clock_ticks(query);
    const auto reference_ticks = timing_arithmetic::clock_ticks(
        index.rows.front().before_delays_seconds);
    const auto bpm = try_normalize(index.rows.front().effective_bpm);
    if (!query_ticks || !reference_ticks || !bpm || bpm->numerator == 0 ||
        index.divisions_per_standard_measure == 0) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "pre-zero bounded timing input exceeds clock bounds")};
    }
    if (*query_ticks >= *reference_ticks) return {.absolute_row = signed_rational_t{0, 1}};
    const auto elapsed_ticks = static_cast<std::uint64_t>(*reference_ticks) -
                               static_cast<std::uint64_t>(*query_ticks);
    const auto row_ticks = timing_arithmetic::rounded_factor_ratio(
        {elapsed_ticks, magnitude(bpm->numerator),
         index.divisions_per_standard_measure, timing_arithmetic::row_quantum},
        {timing_arithmetic::clock_quantum, bpm->denominator, 240});
    if (!row_ticks || *row_ticks > maximum_i64_magnitude) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "pre-zero bounded inverse row exceeds the nanorow range")};
    }
    return {.absolute_row = try_normalize(
                {-static_cast<std::int64_t>(*row_ticks), timing_arithmetic::row_quantum})};
}

auto row_inside_exact_segment(const timing_index_t& index, const timing_segment_t& segment,
                              signed_rational_t query) -> timing_position_query_result_t {
    if (segment.warped) {
        return {.error = error(timing_error_code_t::invalid_document,
                               "audio time does not identify a row on a warp plateau")};
    }
    const auto delta_seconds = subtract_exact(query, segment.begin_seconds);
    if (!delta_seconds || delta_seconds->numerator < 0 || segment.effective_bpm.numerator <= 0 ||
        segment.effective_bpm.denominator == 0) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "inverse timing segment exceeds exact arithmetic bounds")};
    }
    const auto row_delta = positive_fraction(
        {static_cast<std::uint64_t>(delta_seconds->numerator), index.divisions_per_standard_measure,
         static_cast<std::uint64_t>(segment.effective_bpm.numerator)},
        {delta_seconds->denominator, 240, segment.effective_bpm.denominator});
    if (!row_delta || segment.begin_row > maximum_i64_magnitude) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "inverse musical row exceeds exact arithmetic bounds")};
    }
    const auto absolute = add_exact({static_cast<std::int64_t>(segment.begin_row), 1}, *row_delta);
    if (!absolute) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "inverse musical row exceeds exact arithmetic bounds")};
    }
    return {.absolute_row = *absolute};
}

auto row_inside_bounded_segment(const timing_segment_t& segment, signed_rational_t query)
    -> timing_position_query_result_t {
    if (segment.warped) {
        return {.error = error(timing_error_code_t::invalid_document,
                               "audio time does not identify a row on a warp plateau")};
    }
    const auto begin = timing_arithmetic::clock_ticks(segment.begin_seconds);
    const auto end = timing_arithmetic::clock_ticks(segment.end_seconds);
    const auto at = timing_arithmetic::clock_ticks(query);
    const auto row = begin && end && at ? timing_arithmetic::interpolate_row(
        segment.begin_row, segment.end_row, *begin, *end, *at) : std::nullopt;
    if (!row) {
        return {.error = error(timing_error_code_t::arithmetic_overflow,
                               "bounded inverse row exceeds nanorow or clock range")};
    }
    return {.absolute_row = *row};
}

auto row_inside_segment(const timing_index_t& index, const timing_segment_t& segment,
                        signed_rational_t query) -> timing_position_query_result_t {
    return index.bounded_clock ? row_inside_bounded_segment(segment, query)
                               : row_inside_exact_segment(index, segment, query);
}

// The first row whose departure is not before this time.
auto first_row_reaching(const timing_index_t& index, signed_rational_t query)
    -> std::vector<timing_row_state_t>::const_iterator {
    if (index.latest_departures.empty())
        return std::lower_bound(index.rows.begin(), index.rows.end(), query,
                                timing_row_state_t::departure_less);
    const auto latest = std::lower_bound(
        index.latest_departures.begin(), index.latest_departures.end(), query,
        [](signed_rational_t departure, signed_rational_t value) {
            const auto comparison = compare_exact(departure, value);
            return comparison && *comparison < 0;
        });
    return index.rows.begin() + (latest - index.latest_departures.begin());
}

auto warp_position_at(const timing_index_t& index, signed_rational_t query,
                      timing_warp_inverse_side_t side)
    -> std::optional<timing_position_query_result_t> {
    const auto reached = first_row_reaching(index, query);
    if (reached == index.rows.end()) {
        return std::nullopt;
    }
    // The segment that arrives at this row may end on the plateau's time as well.
    const auto reached_index = static_cast<std::size_t>(reached - index.rows.begin());
    const auto first_index = reached_index == 0 ? 0 : reached_index - 1;
    auto warp_entry = std::optional<std::uint64_t>{};
    auto warp_exit = std::optional<std::uint64_t>{};
    for (auto segment_index = first_index; segment_index < index.segments.size(); ++segment_index) {
        const auto& segment = index.segments[segment_index];
        const auto begin_comparison = compare_exact(segment.begin_seconds, query);
        const auto is_backwards = !segment.warped && segment.effective_bpm.numerator < 0;
        if (!begin_comparison || *begin_comparison > 0 || is_backwards) {
            break;
        }
        if (!segment.warped) {
            continue;
        }
        const auto end_comparison = compare_exact(segment.end_seconds, query);
        if (!end_comparison) {
            return timing_position_query_result_t{
                .error = error(timing_error_code_t::invalid_document,
                               "timing index contains an invalid segment time")};
        }
        if (*begin_comparison == 0 && *end_comparison == 0) {
            if (!warp_entry) {
                warp_entry = segment.begin_row;
            }
            warp_exit = segment.end_row;
        }
    }
    if (!warp_entry || !warp_exit) {
        return std::nullopt;
    }
    const auto selected = side == timing_warp_inverse_side_t::entry ? *warp_entry : *warp_exit;
    if (selected > maximum_i64_magnitude) {
        return timing_position_query_result_t{
            .error = error(timing_error_code_t::arithmetic_overflow,
                           "inverse musical row exceeds exact position bounds")};
    }
    const auto row =
        std::ranges::lower_bound(index.rows, selected, {}, &timing_row_state_t::absolute_row);
    if (row == index.rows.end() || row->absolute_row != selected) {
        return timing_position_query_result_t{
            .error = error(timing_error_code_t::invalid_document,
                           "warp endpoint is missing from the timing index")};
    }
    return timing_position_query_result_t{
        .absolute_row = signed_rational_t{static_cast<std::int64_t>(selected), 1},
        .inside_warp = row->inside_warp};
}

struct prepared_inverse_query_t {
    signed_rational_t seconds;
    std::optional<timing_position_query_result_t> result;
};

auto prepare_inverse_query(const timing_index_t& index, signed_rational_t query,
                           timing_inverse_options_t options) -> prepared_inverse_query_t {
    if (index.divisions_per_standard_measure == 0 || index.rows.empty() ||
        index.segments.size() + 1 != index.rows.size() || index.rows.front().absolute_row != 0 ||
        index.rows.back().absolute_row != index.total_rows) {
        return {.result = timing_position_query_result_t{.error = error(
            timing_error_code_t::invalid_document,
            "inverse timing query requires a complete timing index")}};
    }
    const auto before = compare_exact(query, index.rows.front().before_delays_seconds);
    const auto after = compare_exact(query, index.latest_seconds());
    if (!before || !after) {
        return {.result = timing_position_query_result_t{.error = error(
            timing_error_code_t::invalid_document,
            "timing index contains an invalid rational boundary")}};
    }
    if (*before < 0 && options.extrapolate_before_chart) {
        const auto position = index.bounded_clock
            ? extrapolated_row_before_bounded_clock(index, query)
            : extrapolated_row_before_chart(index, query);
        return {.result = position};
    }
    if (*before < 0 || *after > 0) {
        return {.result = timing_position_query_result_t{.error = error(
            timing_error_code_t::position_out_of_range,
            "audio time lies outside chart timing bounds")}};
    }
    if (index.bounded_clock) {
        const auto ticks = timing_arithmetic::clock_ticks(query);
        if (!ticks) {
            return {.result = timing_position_query_result_t{.error = error(
                timing_error_code_t::arithmetic_overflow,
                "inverse timing input exceeds the bounded clock range")}};
        }
        query = timing_arithmetic::clock_value(*ticks);
    }
    return {.seconds = query};
}

} // namespace

auto timing_row_state_t::departure_less(const timing_row_state_t& boundary, signed_rational_t value)
    -> bool {
    const auto comparison = compare_exact(boundary.after_stops_seconds, value);
    return comparison && *comparison < 0;
}

auto timing_index_t::query_position(signed_rational_t seconds, timing_inverse_options_t options) const
    -> timing_coordinate_outcome_t {
    const auto& index = *this;
    auto query = try_normalize(seconds);
    if (!query) {
        return std::unexpected(timing_coordinate_metadata_t{.diagnostic = error(timing_error_code_t::invalid_document,
                               "inverse timing query requires valid rational seconds")});
    }
    auto prepared = prepare_inverse_query(index, *query, options);
    if (prepared.result) return std::move(*prepared.result).into_outcome();
    query = prepared.seconds;

    // A warp collapses every row in its half-open span to one audio time. Find
    // that plateau first so its endpoint choice is independent of neighboring
    // row pauses or segments.
    if (auto warp = warp_position_at(index, *query, options.warp_side)) {
        return std::move(*warp).into_outcome();
    }

    const auto row = first_row_reaching(index, *query);
    if (row == index.rows.end()) {
        return std::unexpected(timing_coordinate_metadata_t{.diagnostic = error(timing_error_code_t::position_out_of_range,
                               "audio time lies outside chart timing bounds")});
    }
    const auto arrival_comparison = compare_exact(*query, row->before_delays_seconds);
    const auto departure_comparison = compare_exact(*query, row->after_stops_seconds);
    if (!arrival_comparison || !departure_comparison) {
        return std::unexpected(timing_coordinate_metadata_t{.diagnostic = error(timing_error_code_t::invalid_document,
                               "timing index contains an invalid row time")});
    }
    if (*arrival_comparison >= 0 && *departure_comparison <= 0) {
        if (row->absolute_row > maximum_i64_magnitude) {
            return std::unexpected(timing_coordinate_metadata_t{.diagnostic = error(timing_error_code_t::arithmetic_overflow,
                                   "inverse musical row exceeds exact position bounds")});
        }
        return timing_query_value_t<signed_rational_t, timing_coordinate_metadata_t>::from(
            signed_rational_t{static_cast<std::int64_t>(row->absolute_row), 1}, {.inside_warp = row->inside_warp});
    }

    const auto row_index = static_cast<std::size_t>(row - index.rows.begin());
    if (*arrival_comparison < 0 && row_index > 0) {
        return row_inside_segment(index, index.segments[row_index - 1], *query).into_outcome();
    }
    return std::unexpected(timing_coordinate_metadata_t{.diagnostic = error(timing_error_code_t::position_out_of_range,
                           "audio time has no musical position in the timing index")});
}

auto timing_position_query_result_t::from(timing_coordinate_outcome_t&& outcome)
    -> timing_position_query_result_t {
    if (outcome) return {.absolute_row = outcome->value, .inside_warp = outcome->metadata.inside_warp,
                          .error = std::move(outcome->metadata.diagnostic)};
    return {.absolute_row = std::nullopt, .inside_warp = outcome.error().inside_warp,
            .error = std::move(outcome.error().diagnostic)};
}

auto timing_index_t::seconds_at(std::uint64_t row, timing_boundary_side_t side) const
    -> timing_query_result_t {
    return timing_query_result_t::from(query_seconds(row, side));
}
auto timing_index_t::seconds_at(exact_chart_row_t row, timing_boundary_side_t side) const
    -> timing_query_result_t {
    return timing_query_result_t::from(query_seconds(row, side));
}
auto timing_index_t::seconds_at(const measure_index_t& measures, local_position_t position,
    timing_boundary_side_t side) const -> timing_query_result_t {
    return timing_query_result_t::from(query_seconds(measures, position, side));
}

auto timing_index_t::row_at(signed_rational_t seconds, timing_inverse_options_t options) const
    -> timing_position_query_result_t {
    return timing_position_query_result_t::from(query_position(seconds, options));
}

auto timing_index_t::latest_seconds() const -> signed_rational_t {
    if (!latest_departures.empty()) return latest_departures.back();
    return rows.empty() ? signed_rational_t{} : rows.back().after_stops_seconds;
}

auto timing_index_t::bpm_at(std::uint64_t row) const -> signed_rational_t {
    return std::prev(std::ranges::upper_bound(rows, row, {}, &timing_row_state_t::absolute_row))->effective_bpm;
}

auto timing_index_t::tail_seconds_per_row() const -> std::optional<double> {
    if (rows.empty() || divisions_per_standard_measure == 0) return std::nullopt;
    const auto bpm = rows.back().effective_bpm;
    if (!bpm_event_t::is_valid_tempo(bpm)) return std::nullopt;
    return 240.0 * static_cast<double>(bpm.denominator) / bpm.numerator /
           divisions_per_standard_measure;
}

auto timing_index_t::seconds_at_approx(std::uint64_t row, chart_end_policy_t policy,
    timing_boundary_side_t side) const -> std::optional<double> {
    if (policy == chart_end_policy_t::clamp_to_end) row = std::min(row, total_rows);
    if (policy == chart_end_policy_t::clamp_to_last_row) {
        if (total_rows == 0) return std::nullopt;
        row = std::min(row, total_rows - 1);
    }
    if (row <= total_rows) {
        const auto query = seconds_at(row, side);
        if (!query.seconds || query.seconds->denominator == 0) return std::nullopt;
        return static_cast<double>(query.seconds->numerator) / query.seconds->denominator;
    }
    if (policy != chart_end_policy_t::extrapolate_tail) return std::nullopt;
    const auto end = seconds_at_approx(total_rows, chart_end_policy_t::reject,
                                      timing_boundary_side_t::after_stops);
    const auto rate = tail_seconds_per_row();
    if (!end || !rate) return std::nullopt;
    const auto value = *end + static_cast<double>(row - total_rows) * *rate;
    return std::isfinite(value) ? std::optional{value} : std::nullopt;
}

namespace {
using wide_int::wide_signed_t;
using wide_int::wide_unsigned_t;

auto gcd_wide(wide_unsigned_t left, wide_unsigned_t right) -> wide_unsigned_t {
    while (right != 0) {
        const auto remainder = left % right;
        left = right;
        right = remainder;
    }
    return left;
}

auto wide_magnitude(wide_signed_t value) -> wide_unsigned_t {
    return value < 0 ? static_cast<wide_unsigned_t>(-(value + 1)) + 1
                     : static_cast<wide_unsigned_t>(value);
}

auto multiply_wide(wide_unsigned_t left, wide_unsigned_t right)
    -> std::optional<wide_unsigned_t> {
    constexpr auto maximum = static_cast<wide_unsigned_t>(-1);
    if (right != 0 && left > maximum / right) return std::nullopt;
    return left * right;
}

auto tail_delta(const timing_index_t& timing, signed_rational_t seconds)
    -> std::optional<std::pair<wide_unsigned_t, wide_unsigned_t>> {
    if (timing.rows.empty() || seconds.denominator == 0)
        return std::nullopt;
    const auto& end = timing.rows.back().after_stops_seconds;
    if (end.denominator == 0) return std::nullopt;
    const auto common = std::gcd(seconds.denominator, end.denominator);
    const auto seconds_scale = end.denominator / common;
    const auto end_scale = seconds.denominator / common;
    const auto seconds_scaled = static_cast<wide_signed_t>(seconds.numerator) * seconds_scale;
    const auto end_scaled = static_cast<wide_signed_t>(end.numerator) * end_scale;
    wide_signed_t difference{};
    if (wide_int::sub_overflow(seconds_scaled, end_scaled, difference) || difference <= 0)
        return std::nullopt;
    auto delta_denominator = multiply_wide(seconds.denominator, seconds_scale);
    if (!delta_denominator) return std::nullopt;
    auto delta_numerator = wide_magnitude(difference);
    const auto delta_gcd = gcd_wide(delta_numerator, *delta_denominator);
    delta_numerator /= delta_gcd;
    *delta_denominator /= delta_gcd;

    return std::pair{delta_numerator, *delta_denominator};
}

auto tail_row_delta(const timing_index_t& timing, signed_rational_t seconds)
    -> std::optional<std::pair<wide_unsigned_t, wide_unsigned_t>> {
    const auto delta = tail_delta(timing, seconds);
    if (!delta || timing.divisions_per_standard_measure == 0) return std::nullopt;
    const auto& bpm = timing.rows.back().effective_bpm;
    // Time past the end moves on, whichever way the last tempo runs.
    if (!bpm_event_t::is_valid_tempo(bpm)) return std::nullopt;
    wide_unsigned_t numerator_factors[]{delta->first,
        static_cast<wide_unsigned_t>(magnitude(bpm.numerator)), timing.divisions_per_standard_measure};
    wide_unsigned_t denominator_factors[]{delta->second, bpm.denominator, 240};
    for (auto& numerator_factor : numerator_factors) {
        for (auto& denominator_factor : denominator_factors) {
            const auto factor_gcd = gcd_wide(numerator_factor, denominator_factor);
            numerator_factor /= factor_gcd;
            denominator_factor /= factor_gcd;
        }
    }
    wide_unsigned_t row_numerator = 1;
    wide_unsigned_t row_denominator = 1;
    for (const auto factor : numerator_factors) {
        const auto product = multiply_wide(row_numerator, factor);
        if (!product) return std::nullopt;
        row_numerator = *product;
    }
    for (const auto factor : denominator_factors) {
        const auto product = multiply_wide(row_denominator, factor);
        if (!product) return std::nullopt;
        row_denominator = *product;
    }
    return std::pair{row_numerator, row_denominator};
}

auto tail_row_at_seconds(const timing_index_t& timing, signed_rational_t seconds)
    -> std::optional<signed_rational_t> {
    const auto delta = tail_row_delta(timing, seconds);
    if (!delta) return std::nullopt;
    auto [row_numerator, row_denominator] = *delta;
    const auto row_gcd = gcd_wide(row_numerator, row_denominator);
    row_numerator /= row_gcd;
    row_denominator /= row_gcd;
    const auto absolute_begin = multiply_wide(timing.total_rows, row_denominator);
    if (!absolute_begin || row_numerator > static_cast<wide_unsigned_t>(-1) - *absolute_begin)
        return std::nullopt;
    auto absolute_numerator = *absolute_begin + row_numerator;
    auto absolute_denominator = row_denominator;
    const auto absolute_gcd = gcd_wide(absolute_numerator, absolute_denominator);
    absolute_numerator /= absolute_gcd;
    absolute_denominator /= absolute_gcd;
    if (absolute_numerator > static_cast<wide_unsigned_t>(std::numeric_limits<std::int64_t>::max()) ||
        absolute_denominator > std::numeric_limits<std::uint64_t>::max()) return std::nullopt;
    return signed_rational_t{static_cast<std::int64_t>(absolute_numerator),
                             static_cast<std::uint64_t>(absolute_denominator)};
}

} // namespace

auto timing_index_t::row_at(signed_rational_t seconds, chart_end_policy_t policy,
    timing_inverse_options_t options) const -> timing_position_query_result_t {
    auto query = row_at(seconds, options);
    if (policy == chart_end_policy_t::reject) return query;
    if (query.absolute_row) {
        if (policy == chart_end_policy_t::clamp_to_last_row && total_rows != 0 &&
            total_rows - 1 <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            const auto end = signed_rational_t{static_cast<std::int64_t>(total_rows - 1), 1};
            const auto comparison = compare_exact(*query.absolute_row, end);
            if (comparison && *comparison > 0) query.absolute_row = end;
        }
        return query;
    }
    if (!query.error || query.error->code != timing_error_code_t::position_out_of_range ||
        rows.empty() || seconds.denominator == 0) return query;
    const auto end = compare_exact(seconds, rows.back().after_stops_seconds);
    if (!end) return query;
    if (*end >= 0 && policy == chart_end_policy_t::extrapolate_tail) {
        const auto row = tail_row_at_seconds(*this, seconds);
        return row ? timing_position_query_result_t{.absolute_row = *row} : query;
    }
    if (policy != chart_end_policy_t::clamp_to_end &&
        policy != chart_end_policy_t::clamp_to_last_row) return query;
    if (total_rows == 0 || (*end < 0 && policy == chart_end_policy_t::clamp_to_last_row)) return query;
    const auto limit = policy == chart_end_policy_t::clamp_to_end ? total_rows : total_rows - 1;
    if (limit > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return query;
    return {.absolute_row = signed_rational_t{*end >= 0 ? static_cast<std::int64_t>(limit) : 0, 1}};
}

auto timing_index_t::row_at_approx(signed_rational_t seconds, chart_end_policy_t policy,
    timing_inverse_options_t options) const -> std::optional<double> {
    const auto query = row_at(seconds, policy, options);
    if (!query.absolute_row || query.absolute_row->denominator == 0) return std::nullopt;
    const auto value = static_cast<double>(query.absolute_row->numerator) /
                       query.absolute_row->denominator;
    return std::isfinite(value) ? std::optional{value} : std::nullopt;
}

auto timing_index_t::row_at_frame(std::uint64_t frame, std::uint32_t sample_rate,
    chart_end_policy_t policy, timing_inverse_options_t options) const -> std::optional<double> {
    if (sample_rate == 0 || frame > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return std::nullopt;
    // Playback's editable-row clamp only extends a nonnegative audio tail.
    if (policy == chart_end_policy_t::clamp_to_last_row && !rows.empty() &&
        rows.back().after_stops_seconds.numerator < 0) return std::nullopt;
    return row_at_approx({static_cast<std::int64_t>(frame), sample_rate}, policy, options);
}

auto timing_arithmetic::compare(signed_rational_t left, signed_rational_t right) -> std::optional<int> {
    return compare_exact(left, right);
}

auto timing_arithmetic::multiply(signed_rational_t left, signed_rational_t right)
    -> std::optional<signed_rational_t> { return multiply_exact(left, right); }
auto timing_arithmetic::interpolate(signed_rational_t begin, signed_rational_t end, signed_rational_t progress)
    -> std::optional<signed_rational_t> { return interpolate_exact(begin, end, progress); }

} // namespace wormedit
