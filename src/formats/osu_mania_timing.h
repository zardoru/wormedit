#pragma once

// Import timing reconstruction: osu! timing points to exact measures, rows and BPMs. The
// functions are generic over the reader's failure and position callbacks, so they live here
// for osu_mania_reader.cpp rather than in a translation unit of their own.

#include "osu_mania_internal.h"

namespace wormedit::osu_mania_detail {

// How far a red line's BPM may drift on import before the chart needs a finer grid.
inline constexpr auto red_line_bpm_tolerance = 0.01L;

inline auto timing_period(const timing_point_t& point) -> long double {
    return point.beat_length * static_cast<long double>(point.meter);
}

inline auto starts_after(const std::vector<timing_point_t>& anchors, long double time) -> std::size_t {
    return static_cast<std::size_t>(
        std::ranges::upper_bound(anchors, time, {}, &timing_point_t::time) - anchors.begin());
}

inline void add_timeline_line(std::vector<timeline_line_t>& timeline, long double time,
                       const timing_point_t& point, bool anchor) {
    if (!timeline.empty() && std::fabs(timeline.back().time - time) < 1.0e-12L) {
        if (anchor) {
            timeline.back().beat_length = point.beat_length;
            timeline.back().meter_numerator = point.meter;
            timeline.back().meter_denominator = 4;
            timeline.back().begins_at_timing_point = true;
        }
        return;
    }
    timeline.push_back({time, point.beat_length, point.meter, 4, anchor});
}

// Stable osu! stores red lines in whole milliseconds, so a red line can sit up to a
// millisecond off its song's beat grid and every note after it then rounds one row off
// that grid. A phase scores how many hit times it explains within their own rounding.
struct osu_phase_score_t {
    std::size_t aligned{};
    long double residual{};

    [[nodiscard]] auto is_better_than(const osu_phase_score_t& other) const -> bool {
        return aligned != other.aligned ? aligned > other.aligned : residual < other.residual;
    }
};

inline auto score_osu_phase(std::span<const long double> times, long double anchor, long double grid)
    -> osu_phase_score_t {
    constexpr auto rounding_ms = 0.5L + 1.0e-9L;
    osu_phase_score_t score;
    for (const auto time : times) {
        const auto steps = (time - anchor) / grid;
        const auto residual = std::fabs(steps - std::round(steps)) * grid;
        if (residual > rounding_ms) continue;
        ++score.aligned;
        score.residual += residual;
    }
    return score;
}

// The red line moves at most one millisecond, and only when a well-populated span then
// sits almost entirely on the 1/48-beat grid; aligned charts keep their source times.
inline auto refined_osu_anchor_time(const timing_point_t& anchor, std::span<const long double> times)
    -> long double {
    constexpr int steps = 100;
    constexpr std::size_t minimum_times = 16;
    const auto grid = anchor.beat_length / 48.0L;
    if (times.size() < minimum_times || std::floor(anchor.time) != anchor.time) return anchor.time;
    const auto unchanged = score_osu_phase(times, anchor.time, grid);
    auto best = unchanged;
    auto best_time = anchor.time;
    for (int step = -steps; step <= steps; ++step) {
        const auto time = anchor.time + static_cast<long double>(step) / steps;
        const auto score = score_osu_phase(times, time, grid);
        if (score.is_better_than(best)) {
            best = score;
            best_time = time;
        }
    }
    const bool confident = best.aligned * 10 >= times.size() * 9;
    return confident && best.aligned > unchanged.aligned ? best_time : anchor.time;
}

inline auto osu_hit_times_between(const std::vector<hit_object_t>& objects, long double begin,
                           long double end) -> std::vector<long double> {
    std::vector<long double> times;
    for (const auto& object : objects) {
        if (object.time >= begin && object.time < end) times.push_back(object.time);
        if (object.end_time && *object.end_time >= begin && *object.end_time < end)
            times.push_back(*object.end_time);
    }
    return times;
}

// Moves each red line, and every green line sharing its millisecond, onto the phase
// its own span's hit objects imply.
inline void refine_osu_anchor_phases(std::vector<timing_point_t>& points,
                              const std::vector<hit_object_t>& objects) {
    std::vector<const timing_point_t*> anchors;
    for (const auto& point : points)
        if (point.uninherited && point.beat_length > 0.0L) anchors.push_back(&point);
    std::ranges::stable_sort(anchors, {}, &timing_point_t::time);
    std::vector<std::pair<long double, long double>> moves;
    for (std::size_t index = 0; index < anchors.size(); ++index) {
        const auto begin = anchors[index]->time;
        const auto end = index + 1 < anchors.size() ? anchors[index + 1]->time
                                                    : std::numeric_limits<long double>::infinity();
        if (begin == end) continue;
        const auto times = osu_hit_times_between(objects, begin, end);
        const auto refined = refined_osu_anchor_time(*anchors[index], times);
        // A move also stretches or squeezes the line before, which must keep its BPM.
        const bool keeps_line_before =
            index == 0 || std::fabs(refined - begin) <= red_line_bpm_tolerance * (begin - anchors[index - 1]->time);
        if (refined != begin && keeps_line_before) moves.emplace_back(begin, refined);
    }
    for (const auto& [source, refined] : moves)
        for (auto& point : points)
            if (point.time == source) point.time = refined;
}

template <typename fail_t>
auto effective_timing_anchors(const std::vector<timing_point_t>& points, fail_t&& fail)
    -> std::vector<timing_point_t> {
    std::vector<timing_point_t> anchors;
    for (const auto& point : points)
        if (point.uninherited) anchors.push_back(point);
    std::ranges::stable_sort(anchors, [](const auto& left, const auto& right) {
        if (left.time != right.time) return left.time < right.time;
        return left.order < right.order;
    });
    if (anchors.empty())
        fail(osu_mania_parse_diagnostic_code_t::missing_timing_anchor,
             "chart has no uninherited timing point from which to derive bar phase");
    std::vector<timing_point_t> unique;
    for (const auto& point : anchors) {
        if (!unique.empty() && unique.back().time == point.time) unique.back() = point;
        else unique.push_back(point);
    }
    return unique;
}

inline auto event_time_bounds(const std::vector<timing_point_t>& points,
                       const std::vector<hit_object_t>& objects,
                       const std::vector<pending_visual_t>& visuals,
                       const timing_point_t& first) -> std::pair<long double, long double> {
    std::vector<long double> times;
    times.reserve(objects.size() * 2 + visuals.size() + points.size());
    for (const auto& object : objects) {
        times.push_back(object.time);
        if (object.end_time) times.push_back(*object.end_time);
    }
    for (const auto& visual : visuals) times.push_back(visual.time);
    for (const auto& point : points) times.push_back(point.time);
    if (times.empty()) times.push_back(first.time);
    const auto [minimum, maximum] = std::minmax_element(times.begin(), times.end());
    return {*minimum, *maximum};
}

template <typename fail_t>
void append_prefix_lines(const std::vector<timing_point_t>& anchors, long double minimum_event,
                         std::size_t max_measures, std::vector<timeline_line_t>& timeline,
                         fail_t&& fail) {
    const auto& first = anchors.front();
    const auto period = timing_period(first);
    if (!std::isfinite(period) || period <= 0.0L)
        fail(osu_mania_parse_diagnostic_code_t::invalid_timing_point,
             "first effective timing point has an invalid bar duration", first.order);
    std::vector<long double> prefix;
    auto cursor = first.time;
    std::size_t generated{};
    while (cursor > minimum_event) {
        cursor -= period;
        prefix.push_back(cursor);
        if (++generated > max_measures)
            fail(osu_mania_parse_diagnostic_code_t::measure_limit,
                 "negative-time objects require more measures than the configured limit");
    }
    if (prefix.empty() && (first.effects & 8U) != 0) {
        cursor -= period;
        prefix.push_back(cursor);
    }
    for (auto line = prefix.rbegin(); line != prefix.rend(); ++line)
        add_timeline_line(timeline, *line, first, false);
    if ((first.effects & 8U) == 0) add_timeline_line(timeline, first.time, first, true);
}

template <typename fail_t>
void append_anchor_span(const std::vector<timing_point_t>& anchors, std::size_t index,
                        long double maximum_event, std::size_t max_measures,
                        std::vector<timeline_line_t>& timeline,
                        std::vector<std::pair<std::size_t, long double>>& suppressed,
                        fail_t&& fail) {
    const auto& anchor = anchors[index];
    const auto next = index + 1 < anchors.size()
                          ? std::optional<long double>(anchors[index + 1].time)
                          : std::nullopt;
    const auto period = timing_period(anchor);
    auto candidate = anchor.time + period;
    if (!std::isfinite(candidate) || candidate <= anchor.time)
        fail(osu_mania_parse_diagnostic_code_t::invalid_timing_point,
             "timing point produces a non-positive or overflowing measure", anchor.order);
    std::size_t generated{};
    if (next) {
        // No bar lines while time counts backwards.
        const bool suppressed_barline = !anchor.reversed && candidate >= *next - 1.0e-12L &&
                                         candidate - *next <= barline_alignment_tolerance_ms;
        if (suppressed_barline) {
            suppressed.emplace_back(anchor.order, candidate - *next);
        } else {
            while (!anchor.reversed && candidate < *next - 1.0e-12L) {
                add_timeline_line(timeline, candidate, anchor, false);
                candidate += period;
                if (!std::isfinite(candidate) || ++generated > max_measures)
                    fail(osu_mania_parse_diagnostic_code_t::measure_limit,
                         "timing-point span exceeds the configured measure limit", anchor.order);
            }
        }
        if ((anchors[index + 1].effects & 8U) == 0)
            add_timeline_line(timeline, *next, anchors[index + 1], true);
        return;
    }
    while (candidate <= maximum_event + 1.0e-12L) {
        add_timeline_line(timeline, candidate, anchor, false);
        candidate += period;
        if (!std::isfinite(candidate) || ++generated > max_measures)
            fail(osu_mania_parse_diagnostic_code_t::measure_limit,
                 "chart tail exceeds the configured measure limit", anchor.order);
    }
    add_timeline_line(timeline, candidate, anchor, false);
}

template <typename fail_t>
auto derive_timing_geometry(const std::vector<timing_point_t>& points,
                            const std::vector<hit_object_t>& objects,
                            const std::vector<pending_visual_t>& visuals,
                            const osu_mania_parse_options_t& options, fail_t&& fail)
    -> timing_geometry_plan_t {
    timing_geometry_plan_t result;
    result.anchors = effective_timing_anchors(points, fail);
    const auto [minimum, maximum] = event_time_bounds(points, objects, visuals,
                                                       result.anchors.front());
    append_prefix_lines(result.anchors, minimum, options.max_measures, result.timeline, fail);
    for (std::size_t index = 0; index < result.anchors.size(); ++index) {
        append_anchor_span(result.anchors, index, maximum, options.max_measures,
                           result.timeline, result.suppressed_lines, fail);
        if (result.timeline.size() > options.max_measures + 1)
            fail(osu_mania_parse_diagnostic_code_t::measure_limit,
                 "chart exceeds the configured measure limit", result.anchors[index].order);
    }
    if (result.timeline.size() < 2) {
        const auto& last = result.anchors.back();
        add_timeline_line(result.timeline, last.time + timing_period(last), last, false);
    }
    return result;
}

inline auto quarter_beats_between(const std::vector<timing_point_t>& anchors, long double begin,
                           long double end) -> long double {
    const auto next = starts_after(anchors, begin);
    auto active = next == 0 ? 0 : next - 1;
    auto cursor = begin;
    long double beats{};
    for (std::size_t index = next; index < anchors.size(); ++index) {
        const auto& anchor = anchors[index];
        if (anchor.time >= end) break;
        if (anchor.time > cursor) {
            beats += (anchor.time - cursor) / anchors[active].beat_length;
            cursor = anchor.time;
        }
        active = index;
    }
    if (end > cursor) beats += (end - cursor) / anchors[active].beat_length;
    return beats;
}

inline auto rows_in_beats(long double beats, std::uint64_t divisions) -> long double {
    return beats * static_cast<long double>(divisions) / 4.0L;
}

// Whole rows change the BPM of a short red line: 1 ms at 140 BPM is half a row of the usual grid.
inline auto keeps_red_line_bpms(const std::vector<timing_point_t>& anchors, std::uint64_t divisions,
                                long double tolerance) -> bool {
    for (std::size_t index = 0; index + 1 < anchors.size(); ++index) {
        const auto rows = rows_in_beats(
            (anchors[index + 1].time - anchors[index].time) / anchors[index].beat_length, divisions);
        if (std::fabs(std::max(1.0L, std::round(rows)) - rows) > rows * tolerance) return false;
    }
    return true;
}

// The usual grid, or the coarsest multiple of it that keeps the BPM of every red line. Lines that
// nearly stop time can need more than the finest one; those stay a little too fast.
inline auto osu_grid_divisions(const std::vector<timing_point_t>& anchors) -> std::uint64_t {
    constexpr auto finest = default_divisions_per_standard_measure * 100'000;
    constexpr auto finer_tolerance = red_line_bpm_tolerance / 10.0L;
    auto divisions = default_divisions_per_standard_measure;
    if (keeps_red_line_bpms(anchors, divisions, red_line_bpm_tolerance)) return divisions;
    do divisions *= 10;
    while (divisions < finest && !keeps_red_line_bpms(anchors, divisions, finer_tolerance));
    return divisions;
}

// On a fine grid a measure still takes a length of the usual grid when that is as good.
inline auto whole_measure_rows(long double rows, std::uint64_t divisions) -> std::uint64_t {
    constexpr auto tolerance = 0.0001L;
    const auto step = static_cast<long double>(divisions / default_divisions_per_standard_measure);
    const auto usual = std::round(rows / step) * step;
    const auto whole = usual > 0.0L && std::fabs(usual - rows) <= rows * tolerance ? usual : std::round(rows);
    return std::max<std::uint64_t>(1, static_cast<std::uint64_t>(whole));
}

template <typename fail_t>
auto quantized_measure_length(long double beats, std::uint64_t divisions, bool& quantized, fail_t&& fail)
    -> rational_t {
    const auto raw_rows = rows_in_beats(beats, divisions);
    if (!std::isfinite(raw_rows) || raw_rows > static_cast<long double>(divisions) * 1'000'000.0L)
        fail(osu_mania_parse_diagnostic_code_t::measure_limit,
             "osu! timing span exceeds the bounded editor measure limit");
    const auto rows = whole_measure_rows(raw_rows, divisions);
    quantized = quantized || std::fabs(raw_rows - static_cast<long double>(rows)) > 1.0e-9L;
    const auto divisor = std::gcd(rows, divisions);
    return {rows / divisor, divisions / divisor};
}

template <typename fail_t>
auto derive_measure_lengths(const std::vector<timeline_line_t>& timeline,
                           const std::vector<timing_point_t>& anchors, bool& quantized,
                           fail_t&& fail) -> std::pair<std::vector<rational_t>, std::uint64_t> {
    std::vector<rational_t> lengths;
    lengths.reserve(timeline.size() - 1);
    const auto divisions = osu_grid_divisions(anchors);
    for (std::size_t index = 0; index + 1 < timeline.size(); ++index) {
        const auto& begin = timeline[index];
        const auto end = timeline[index + 1].time;
        const auto duration = end - begin.time;
        const auto beats = quarter_beats_between(anchors, begin.time, end);
        if (!std::isfinite(duration) || duration <= 0.0L || !std::isfinite(beats) || beats <= 0.0L)
            fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                 "measure timeline contains a non-positive interval");
        lengths.push_back(quantized_measure_length(beats, divisions, quantized, fail));
    }
    return {std::move(lengths), divisions};
}

inline auto measure_row_boundaries(long double begin, long double end,
                            const std::vector<timing_point_t>& anchors,
                            std::uint64_t& capacity, bool& quantized)
    -> std::vector<std::pair<long double, std::uint64_t>> {
    std::vector<std::pair<long double, std::uint64_t>> result{{begin, 0}};
    for (auto index = starts_after(anchors, begin); index < anchors.size() && anchors[index].time < end; ++index)
        result.emplace_back(anchors[index].time, 0);
    result.emplace_back(end, 0);
    if (capacity < result.size() - 1) {
        capacity = result.size() - 1;
        quantized = true;
    }
    const auto beats = quarter_beats_between(anchors, begin, end);
    for (std::size_t index = 1; index + 1 < result.size(); ++index) {
        const auto fraction = quarter_beats_between(anchors, begin, result[index].first) / beats;
        const auto nearest = static_cast<std::uint64_t>(std::llround(fraction * capacity));
        const auto maximum = capacity - (result.size() - index - 1);
        const auto aligned = std::clamp(nearest, result[index - 1].second + 1, maximum);
        quantized = quantized || aligned != nearest;
        result[index].second = aligned;
    }
    result.back().second = capacity;
    return result;
}

template <typename fail_t>
auto make_editable_measures(const std::vector<rational_t>& lengths,
                            const std::vector<timeline_line_t>& timeline,
                            const std::vector<timing_point_t>& anchors, std::uint64_t divisions,
                            bool& quantized, fail_t&& fail) -> editable_measure_plan_t {
    editable_measure_plan_t result;
    result.measures.reserve(lengths.size());
    result.geometries.reserve(lengths.size());
    for (std::size_t index = 0; index < lengths.size(); ++index) {
        const auto capacity = validate_measure(divisions, {.length = lengths[index]});
        if (!capacity)
            fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                 "derived osu! measure exceeds the editor's exact row capacity");
        measure_chunk_t measure;
        measure.id = measure_id_t{static_cast<std::uint64_t>(index + 1)};
        measure.definition = {.length = lengths[index], .meter = std::nullopt};
        const auto& line = timeline[index];
        auto rows = *capacity.row_capacity;
        auto boundaries = measure_row_boundaries(line.time, timeline[index + 1].time,
                                                 anchors, rows, quantized);
        const auto common = std::gcd(rows, divisions);
        measure.definition.length = {rows / common, divisions / common};
        const auto expected = static_cast<long double>(line.meter_numerator) /
                              static_cast<long double>(line.meter_denominator);
        const auto actual = static_cast<long double>(rows) / divisions;
        const bool crosses_timing_point = boundaries.size() > 2;
        if (!crosses_timing_point && std::fabs(actual - expected) < 1.0e-9L &&
            line.meter_numerator > 0 && line.meter_denominator > 0)
            measure.definition.meter = meter_t{static_cast<std::uint32_t>(line.meter_numerator),
                                               static_cast<std::uint32_t>(line.meter_denominator)};
        result.measures.push_back(std::move(measure));
        result.geometries.push_back(
            {line.time, timeline[index + 1].time, rows, std::move(boundaries)});
    }
    if (result.measures.empty())
        fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
             "osu! timing did not produce an editable measure");
    return result;
}

using row_boundary_t = std::pair<long double, std::uint64_t>;

// Source times are rounded to whole milliseconds, so on a fine grid most of them miss the row the
// charter meant. Take the row of the usual grid when it rounds to the same millisecond.
inline auto usual_grid_row(std::uint64_t row, const row_boundary_t& begin, const row_boundary_t& end,
                           std::uint64_t step) -> std::uint64_t {
    constexpr auto rounding_ms = 0.5L;
    if (row == begin.second) return row;
    const auto usual = (row + step / 2) / step * step;
    if (usual < begin.second || usual > end.second) return row;
    const auto moved = static_cast<long double>(usual > row ? usual - row : row - usual) *
                       (end.first - begin.first) / static_cast<long double>(end.second - begin.second);
    return moved < rounding_ms ? usual : row;
}

inline auto position_at_time(long double time, const std::vector<measure_geometry_t>& geometries,
                      const std::vector<measure_chunk_t>& measures,
                      const std::vector<timing_point_t>& anchors, std::uint64_t divisions)
    -> std::optional<local_position_t> {
    const auto found = std::upper_bound(geometries.begin(), geometries.end(), time,
                                        [](long double value, const auto& measure) {
                                            return value < measure.begin;
                                        });
    if (found == geometries.begin()) return std::nullopt;
    const auto index = static_cast<std::size_t>(std::distance(geometries.begin(), found) - 1);
    if (index >= geometries.size() || time < geometries[index].begin - 1.0e-12L ||
        time >= geometries[index].end + 1.0e-12L)
        return std::nullopt;
    const auto& boundaries = geometries[index].row_boundaries;
    const auto after = std::upper_bound(boundaries.begin(), boundaries.end(), time,
        [](long double value, const auto& boundary) { return value < boundary.first; });
    const auto right = after == boundaries.end() ? std::prev(after) : after;
    const auto left = std::prev(right);
    const auto total_beats = quarter_beats_between(anchors, left->first, right->first);
    auto fraction = quarter_beats_between(anchors, left->first, time) / total_beats;
    if (fraction < 0.0L && fraction > -1.0e-12L) fraction = 0.0L;
    auto row = static_cast<std::uint64_t>(
        std::llround(fraction * static_cast<long double>(right->second - left->second))) +
        left->second;
    row = usual_grid_row(row, *left, *right, divisions / default_divisions_per_standard_measure);
    // A time that rounds onto the next bar line belongs on that downbeat.
    if (row >= geometries[index].capacity && index + 1 < measures.size())
        return local_position_t{measures[index + 1].id, 0};
    if (row >= geometries[index].capacity) row = geometries[index].capacity - 1;
    return local_position_t{measures[index].id, row};
}

template <typename fail_t>
auto source_microseconds(long double milliseconds, fail_t&& fail, std::size_t order = 0)
    -> std::int64_t {
    // Use the same binary64 fractional rounding on every platform: extended
    // precision can place decimal half ties just below their microsecond boundary.
    // Larger timestamps need checked integer scaling to avoid rounded overflow.
    if (std::isfinite(milliseconds) && std::fabs(milliseconds) < 0x1p43L)
        return static_cast<std::int64_t>(std::round(static_cast<double>(milliseconds) * 1000.0));

    const auto reject = [&] {
        fail(osu_mania_parse_diagnostic_code_t::invalid_timing_point,
             "timing point exceeds the supported microsecond source grid", order);
    };
    constexpr auto exclusive_limit = 0x1p63L;
    if (!std::isfinite(milliseconds) || milliseconds < -exclusive_limit ||
        milliseconds >= exclusive_limit)
        reject();
    constexpr auto scale = std::int64_t{1000};
    constexpr auto minimum = std::numeric_limits<std::int64_t>::min();
    constexpr auto maximum = std::numeric_limits<std::int64_t>::max();
    const auto whole_ms = static_cast<std::int64_t>(milliseconds);
    if (whole_ms < minimum / scale || whole_ms > maximum / scale) reject();
    const auto whole_us = whole_ms * scale;
    const auto fractional_us = static_cast<std::int64_t>(
        std::round((milliseconds - static_cast<long double>(whole_ms)) * scale));
    if ((fractional_us < 0 && whole_us < minimum - fractional_us) ||
        (fractional_us > 0 && whole_us > maximum - fractional_us))
        reject();
    return whole_us + fractional_us;
}

template <typename fail_t>
auto source_origin_seconds(long double milliseconds, fail_t&& fail) -> signed_rational_t {
    const auto microseconds = source_microseconds(milliseconds, fail);
    const auto magnitude = microseconds < 0
                               ? static_cast<std::uint64_t>(-(microseconds + 1)) + 1
                               : static_cast<std::uint64_t>(microseconds);
    const auto common = std::gcd(magnitude, std::uint64_t{1'000'000});
    return {microseconds / static_cast<std::int64_t>(common), 1'000'000 / common};
}

template <typename fail_t>
auto osu_measure_index(const chart_document_t& chart, fail_t&& fail) -> measure_index_t {
    auto built = measure_index_t::from(chart);
    if (!built.has_value())
        fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
             "derived osu! measure geometry is invalid");
    return std::move(built).value();
}

template <typename fail_t>
auto span_bpm(std::uint64_t rows, std::uint64_t divisions, std::uint64_t microseconds,
              fail_t&& fail, std::size_t order) -> signed_rational_t {
    // Cross-reduce before multiplication; timing over the complete span then
    // cancels the row count and retains a common microsecond denominator.
    auto factor = std::uint64_t{240'000'000};
    auto common = std::gcd(rows, divisions);
    rows /= common;
    divisions /= common;
    common = std::gcd(factor, microseconds);
    factor /= common;
    microseconds /= common;
    common = std::gcd(rows, microseconds);
    rows /= common;
    microseconds /= common;
    common = std::gcd(factor, divisions);
    factor /= common;
    divisions /= common;
    if (microseconds == 0 || divisions > UINT64_MAX / microseconds || rows > UINT64_MAX / factor)
        fail(osu_mania_parse_diagnostic_code_t::invalid_timing_point,
             "effective editor BPM exceeds the bounded timing representation", order);
    const auto numerator = rows * factor;
    const auto denominator = divisions * microseconds;
    if (numerator > static_cast<std::uint64_t>(INT64_MAX) || denominator > INT64_MAX)
        fail(osu_mania_parse_diagnostic_code_t::invalid_timing_point,
             "effective editor BPM exceeds the bounded timing representation", order);
    return {static_cast<std::int64_t>(numerator), denominator};
}

inline auto simple_exact_tail_bpm(const timing_point_t& point, std::uint64_t rows,
                           std::uint64_t divisions, long double duration_ms)
    -> std::optional<signed_rational_t> {
    const auto original = rationalize(60'000.0L / point.beat_length);
    if (!original || original->numerator > 1'000'000 || original->denominator > 1'000'000)
        return std::nullopt;
    const auto exact_ms = static_cast<long double>(rows) * 240'000.0L / divisions *
                          original->denominator / original->numerator;
    if (std::fabs(exact_ms - duration_ms) > 1.0e-8L) return std::nullopt;
    // Only the final span may retain a non-microsecond period: it cannot cause
    // an LCM cascade. The small coefficients also bound subsequent queries.
    return signed_rational_t{static_cast<std::int64_t>(original->numerator), original->denominator};
}

template <typename position_t, typename fail_t>
auto adjusted_osu_bpms(const chart_document_t& chart,
                       const std::vector<timing_point_t>& anchors, long double chart_end,
                       position_t&& position_at,
                       fail_t&& fail) -> std::unordered_map<std::size_t, signed_rational_t> {
    const auto measures = osu_measure_index(chart, fail);
    std::unordered_map<std::size_t, signed_rational_t> result;
    for (std::size_t index = 0; index < anchors.size(); ++index) {
        const auto& begin = anchors[index];
        const auto end_time = index + 1 < anchors.size() ? anchors[index + 1].time : chart_end;
        const auto begin_position = position_at(begin.time);
        const auto end_position = index + 1 < anchors.size() ? position_at(end_time) : std::nullopt;
        if (!begin_position || (index + 1 < anchors.size() && !end_position))
            fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                 "timing point falls outside the derived measure timeline", begin.order);
        const auto first = measures.row_of(*begin_position);
        const auto last = end_position ? measures.row_of(*end_position)
                                       : std::optional<std::uint64_t>{measures.total_rows};
        if (!first || !last || *last <= *first) continue;
        const auto first_us = source_microseconds(begin.time, fail, begin.order);
        const auto last_us = source_microseconds(end_time, fail, begin.order);
        // Positive source spans below one microsecond remain editable. Their
        // bounded minimum duration contributes at most one microsecond each.
        const auto elapsed = static_cast<std::uint64_t>(last_us) -
                             static_cast<std::uint64_t>(first_us);
        const auto exact_tail = index + 1 == anchors.size()
            ? simple_exact_tail_bpm(begin, *last - *first,
                chart.divisions_per_standard_measure, end_time - begin.time)
            : std::nullopt;
        result.emplace(begin.order, exact_tail ? *exact_tail : span_bpm(*last - *first,
            chart.divisions_per_standard_measure, std::max<std::uint64_t>(1, elapsed),
            fail, begin.order));
    }
    return result;
}

template <typename position_t, typename fail_t>
void ensure_hold_tail_room(chart_document_t& chart, std::vector<measure_geometry_t>& geometries,
                           const std::vector<hit_object_t>& objects, long double beat_length,
                           std::size_t maximum_measures, position_t&& position_at, fail_t&& fail) {
    const auto index = osu_measure_index(chart, fail);
    const bool needs_tail = std::ranges::any_of(objects, [&](const auto& object) {
        if (!object.end_time || *object.end_time <= object.time) return false;
        const auto head = position_at(object.time);
        const auto tail = position_at(*object.end_time);
        if (!head || !tail) return false;
        const auto first = index.row_of(*head);
        const auto last = index.row_of(*tail);
        return first && last && *first == *last && *first == index.total_rows - 1;
    });
    if (!needs_tail) return;
    if (chart.measures.size() >= maximum_measures)
        fail(osu_mania_parse_diagnostic_code_t::measure_limit,
             "preserving a positive hold requires one additional tail measure");
    const auto begin = geometries.back().end;
    const auto end = begin + beat_length * 4.0L;
    if (!std::isfinite(end) || end <= begin)
        fail(osu_mania_parse_diagnostic_code_t::invalid_timing_point,
             "positive hold tail produces an invalid measure");
    chart.measures.push_back({.id = measure_id_t{chart.measures.back().id.value + 1},
                              .definition = {{1, 1}, meter_t{4, 4}}});
    geometries.push_back({begin, end, chart.divisions_per_standard_measure,
                         {{begin, 0}, {end, chart.divisions_per_standard_measure}}});
}

template <typename fail_t>
auto positive_hold_end(const measure_index_t& measures, local_position_t head,
                       local_position_t tail, bool& quantized, fail_t&& fail, std::size_t order)
    -> local_position_t {
    const auto begin = measures.row_of(head);
    const auto end = measures.row_of(tail);
    if (begin && end && *end > *begin) return tail;
    const auto next = begin ? measures.position_at(*begin + 1) : std::nullopt;
    if (!next)
        fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
             "positive hold has no bounded editable endpoint", order);
    quantized = true;
    return *next;
}

template <typename position_t, typename object_id_t, typename fail_t>
void append_initial_osu_bpm(chart_document_t& chart, const std::vector<timing_point_t>& anchors,
                            long double origin, position_t&& position_at,
                            object_id_t&& take_object_id, fail_t&& fail) {
    const auto measures = osu_measure_index(chart, fail);
    const auto position = position_at(anchors.front().time);
    const auto row = position ? measures.row_of(*position) : std::nullopt;
    if (!row || *row == 0) return;
    const auto begin_us = source_microseconds(origin, fail);
    const auto end_us = source_microseconds(anchors.front().time, fail, anchors.front().order);
    const auto elapsed = static_cast<std::uint64_t>(end_us) - static_cast<std::uint64_t>(begin_us);
    chart.bpms.push_back({.id = take_object_id(anchors.front().order),
                          .position = {chart.measures.front().id, 0},
                          .beats_per_minute = span_bpm(*row, chart.divisions_per_standard_measure,
                              std::max<std::uint64_t>(1, elapsed), fail, anchors.front().order)});
}

} // namespace wormedit::osu_mania_detail
