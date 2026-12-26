#include <wormedit/core/timing_passage.h>

#include "chart_position_storage.h"
#include "id_ceiling.h"
#include "timing_arithmetic.h"
#include "timing_grid.h"
#include <wormedit/core/measure_editor.h>
#include <wormedit/core/rational.h>
#include <wormedit/core/timing.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <ranges>
#include <utility>

namespace wormedit {
namespace {

// A passage edge this close to a row or bar line is on it.
constexpr auto edge_tolerance_seconds = 0.00001L;
constexpr auto nanoseconds_per_second = 1.0e9L;

auto failure(const char* message) -> diagnostic_list_t {
    return {error(diagnostic_code_t::invalid_binding, message)};
}

auto length_seconds(const timing_passage_line_t& line) -> long double {
    return to_long_double(line.milliseconds) / 1000.0L;
}

auto length_seconds(const timing_passage_t& passage) -> long double {
    long double seconds{};
    for (const auto& line : passage.lines) seconds += length_seconds(line);
    return seconds;
}

auto begin_seconds(const timing_passage_t& passage) -> long double {
    return to_long_double(passage.begin_milliseconds) / 1000.0L;
}

auto line_beats(const timing_passage_line_t& line) -> long double {
    return length_seconds(line) * to_long_double(line.beats_per_minute) / 60.0L;
}

struct chart_clock_t {
    measure_index_t measures;
    timing_index_t timing;

    static auto from(const chart_document_t& chart) -> std::optional<chart_clock_t> {
        auto measures = measure_index_t::from(chart);
        auto timing = timing_index_t::from(chart, {.allow_bounded_clock = true});
        if (!measures || !timing.value) return std::nullopt;
        return chart_clock_t{std::move(*measures), std::move(*timing.value)};
    }

    [[nodiscard]] auto seconds_at(std::uint64_t row) const -> std::optional<long double> {
        const auto time = timing.seconds_at(row);
        return time ? std::optional{to_long_double(*time.seconds)} : std::nullopt;
    }

    // Past the end of the chart its last BPM goes on.
    [[nodiscard]] auto row_at(long double seconds) const -> std::optional<long double> {
        const signed_rational_t exact{std::llround(seconds * nanoseconds_per_second),
                                      static_cast<std::uint64_t>(nanoseconds_per_second)};
        const auto found = timing.row_at(exact, chart_end_policy_t::extrapolate_tail);
        if (!found || found.absolute_row->numerator < 0) return std::nullopt;
        return to_long_double(*found.absolute_row);
    }

    [[nodiscard]] auto bpm_at(std::uint64_t row) const -> signed_rational_t {
        return std::prev(std::ranges::upper_bound(timing.rows, row, {}, &timing_row_state_t::absolute_row))
            ->effective_bpm;
    }

    [[nodiscard]] auto seconds_per_row(std::uint64_t row) const -> long double {
        return 240.0L / to_long_double(bpm_at(row)) / static_cast<long double>(timing.divisions_per_standard_measure);
    }

    // The row of a passage's edge: a bar line when one is there, else the nearest row.
    [[nodiscard]] auto edge_row(long double seconds) const -> std::optional<std::uint64_t> {
        const auto exact = row_at(seconds);
        if (!exact) return std::nullopt;
        const auto nearest = static_cast<std::uint64_t>(std::llround(*exact));
        const auto after = std::ranges::lower_bound(measures.entries, nearest, {},
                                                    &measure_index_entry_t::absolute_begin_row);
        const auto is_here = [&](std::uint64_t row) {
            return std::fabs(static_cast<long double>(row) - *exact) * seconds_per_row(row) <= edge_tolerance_seconds;
        };
        if (after != measures.entries.end() && is_here(after->absolute_begin_row)) return after->absolute_begin_row;
        if (after != measures.entries.begin() && is_here(std::prev(after)->absolute_begin_row))
            return std::prev(after)->absolute_begin_row;
        return nearest;
    }
};

struct written_line_t {
    long double begin_seconds{}; // from the start of the passage
    long double end_seconds{};
    std::uint64_t first_row{}; // from the passage's first row
    std::uint64_t rows{};
    signed_rational_t beats_per_minute;
};

struct written_passage_t {
    std::uint64_t old_first{}, old_last{}; // the rows it replaces
    std::uint64_t new_first{}, rows{};
    long double begin_seconds{};
    std::vector<written_line_t> lines;
    signed_rational_t bpm_after;

    [[nodiscard]] auto new_last() const -> std::uint64_t { return new_first + rows; }
    [[nodiscard]] auto contains(std::uint64_t old_row) const -> bool {
        return old_row >= old_first && old_row < old_last;
    }
    [[nodiscard]] auto row_at(long double seconds) const -> std::uint64_t {
        const auto elapsed = std::max(0.0L, seconds - begin_seconds);
        const auto after = std::ranges::upper_bound(lines, elapsed, {}, &written_line_t::begin_seconds);
        const auto& line = after == lines.begin() ? *after : *std::prev(after);
        const auto part = std::min(1.0L, (elapsed - line.begin_seconds) / (line.end_seconds - line.begin_seconds));
        return new_first + line.first_row +
               static_cast<std::uint64_t>(std::llround(part * static_cast<long double>(line.rows)));
    }

    // Line ends are whole nanoseconds, and the last one is exactly where the chart's timing resumes.
    auto write_lines(const timing_passage_t& passage, long double total_seconds, std::uint64_t divisions)
        -> diagnostic_list_t {
        const auto nanoseconds = [](long double seconds) { return std::llround(seconds * nanoseconds_per_second); };
        long double end{};
        for (const auto& line : passage.lines) {
            const auto begin = lines.empty() ? 0 : nanoseconds(lines.back().end_seconds);
            end += length_seconds(line);
            const auto end_ns = nanoseconds(&line == &passage.lines.back() ? total_seconds : end);
            if (end_ns <= begin) return failure("A timing line is too short.");
            const auto line_rows = timing_grid::whole_rows(timing_grid::rows_in_beats(line_beats(line), divisions));
            if (line_rows > static_cast<long double>(measure_edit_limits_t{}.maximum_rows_per_measure))
                return failure("A timing line has too many beats. Split it into shorter lines.");
            const auto count = static_cast<std::uint64_t>(line_rows);
            const auto bpm = timing_arithmetic::bpm_across(count, divisions,
                {static_cast<std::uint64_t>(end_ns - begin), static_cast<std::uint64_t>(nanoseconds_per_second)});
            if (!bpm) return failure("A timing line's BPM is not exact enough for the chart. Round its length or BPM.");
            lines.push_back({.begin_seconds = static_cast<long double>(begin) / nanoseconds_per_second,
                             .end_seconds = static_cast<long double>(end_ns) / nanoseconds_per_second,
                             .first_row = rows, .rows = count, .beats_per_minute = *bpm});
            rows += count;
        }
        return {};
    }
};

auto check_request(const chart_document_t& chart, std::span<const timing_passage_t> passages) -> diagnostic_list_t {
    if (chart.source_family == format_family_t::bms || chart.bms_control_tree)
        return failure("Scripts cannot write timing lines into a BMS chart.");
    if (std::ranges::any_of(timing_categories, [&](const auto& category) {
            const auto& link = chart.timing_links.value(category.kind);
            return link && !link->is_local_override;
        }))
        return failure("This chart shares timing with another difficulty. Unlink it before writing timing lines.");
    std::size_t count{};
    for (const auto& passage : passages) {
        count += passage.lines.size();
        if (passage.lines.empty()) return failure("Each timing passage needs at least one line.");
        for (const auto& line : passage.lines)
            if (line.milliseconds.numerator == 0 || line.milliseconds.denominator == 0 ||
                line.beats_per_minute.numerator == 0 || line.beats_per_minute.denominator == 0)
                return failure("Timing lines need a positive length and BPM.");
    }
    if (count > maximum_timing_passage_lines) return failure("Too many timing lines in one run.");
    return {};
}

// Stops, delays and warps have no place on a line, which has only a length and a BPM.
auto has_time_shape_inside(const chart_document_t& chart, const measure_index_t& measures,
                           const written_passage_t& passage) -> bool {
    return std::ranges::any_of(chart.pauses, [&](const auto& pause) {
               const auto row = measures.row_of(pause.position);
               return !row || passage.contains(*row);
           }) ||
           std::ranges::any_of(chart.warps, [&](const auto& warp) {
               const auto begin = measures.row_of(warp.span.begin), end = measures.row_of(warp.span.end);
               return !begin || !end || (*begin < passage.old_last && *end > passage.old_first);
           });
}

// The grid must place each passage's edges as well as its lines.
auto grid_for(const chart_document_t& chart, const chart_clock_t& clock, std::span<const timing_passage_t> passages)
    -> std::optional<std::uint64_t> {
    std::vector<long double> beats;
    std::vector<long double> edges;
    for (const auto& passage : passages) {
        for (const auto& line : passage.lines) beats.push_back(line_beats(line));
        edges.push_back(begin_seconds(passage));
        edges.push_back(begin_seconds(passage) + length_seconds(passage));
    }
    auto divisions = timing_grid::divisions_keeping_bpms(beats, chart.divisions_per_standard_measure);
    for (const auto edge : edges) {
        const auto row = clock.row_at(edge);
        if (!row) return std::nullopt;
        const auto seconds_per_row = clock.seconds_per_row(static_cast<std::uint64_t>(*row));
        const auto is_placed = [&] {
            const auto scale = static_cast<long double>(divisions / chart.divisions_per_standard_measure);
            const auto fine = *row * scale;
            return std::fabs(fine - std::round(fine)) * seconds_per_row / scale <= edge_tolerance_seconds;
        };
        while (!is_placed() && divisions <= timing_grid::finest_divisions / 10) divisions *= 10;
    }
    return divisions;
}

class passage_rewrite_t {
  public:
    passage_rewrite_t(chart_document_t& chart, chart_clock_t clock, object_id_t first_id)
        : chart_(chart), clock_(std::move(clock)), next_object_(first_id) {}

    auto plan(std::span<const timing_passage_t> passages) -> diagnostic_list_t {
        for (const auto& source : passages) {
            const auto first = clock_.edge_row(begin_seconds(source));
            const auto last = clock_.edge_row(begin_seconds(source) + length_seconds(source));
            if (!first || !last || *last <= *first) return failure("A timing passage is too short for the chart's grid.");
            written_passage_t written{.old_first = *first, .old_last = *last, .bpm_after = clock_.bpm_at(*last)};
            if (!passages_.empty() && *first < passages_.back().old_last) return failure("Timing passages overlap.");
            if (has_time_shape_inside(chart_, clock_.measures, written))
                return failure("Timing lines cannot replace stops, delays or warps. Remove those first.");
            const auto begin = clock_.seconds_at(*first), end = clock_.seconds_at(*last);
            if (!begin || !end) return failure("A timing passage has no place in the chart's timing.");
            written.begin_seconds = *begin;
            written.new_first = new_row(*first).value_or(*first);
            if (auto errors = written.write_lines(source, *end - *begin, chart_.divisions_per_standard_measure);
                !errors.empty()) return errors;
            passages_.push_back(std::move(written));
        }
        return {};
    }

    auto apply() -> diagnostic_list_t {
        auto moves = planned_moves();
        if (!moves) return failure("An object has no time in the chart's timing.");
        auto measures = rebuilt_measures();
        const auto new_index = measure_index_t::from(chart_document_t{.id = chart_.id,
            .divisions_per_standard_measure = chart_.divisions_per_standard_measure, .measures = measures});
        if (!new_index) return new_index.error();
        for (const auto& move : *moves) {
            const auto position = new_index->position_at(move.row, move.chart_end);
            if (!position) return failure("Timing lines would move an object past the end of the chart.");
            *move.position = *position;
        }
        auto old_measures = std::exchange(chart_.measures, std::move(measures));
        diagnostic_list_t errors;
        if (!rehome_measure_objects(chart_, old_measures, errors)) return errors;
        for (auto& measure : chart_.measures) sort_by_row(measure);
        lengthen_collapsed_holds(*new_index);
        return add_bpms(*new_index);
    }

  private:
    struct move_t {
        local_position_t* position{};
        std::uint64_t row{};
        measure_chart_end_policy_t chart_end{};
    };
    struct bar_t {
        std::uint64_t row{};
        // Absent for a bar line the passages add.
        const measure_chunk_t* source{};
    };

    // The last passage that starts at or before a row.
    [[nodiscard]] auto passage_before(std::uint64_t old_row) const -> const written_passage_t* {
        const auto after = std::ranges::upper_bound(passages_, old_row, {}, &written_passage_t::old_first);
        return after == passages_.begin() ? nullptr : &*std::prev(after);
    }

    [[nodiscard]] auto is_replaced(std::uint64_t old_row) const -> bool {
        const auto* passage = passage_before(old_row);
        return passage && passage->contains(old_row);
    }

    [[nodiscard]] auto new_row(std::uint64_t old_row) const -> std::optional<std::uint64_t> {
        const auto* passage = passage_before(old_row);
        if (!passage) return old_row;
        if (!passage->contains(old_row)) return old_row - passage->old_last + passage->new_last();
        const auto seconds = clock_.seconds_at(old_row);
        return seconds ? std::optional{passage->row_at(*seconds)} : std::nullopt;
    }

    // The passages' own BPMs replace the ones there; every other position moves.
    auto planned_moves() -> std::optional<std::vector<move_t>> {
        std::erase_if(chart_.bpms, [&](const auto& bpm) {
            const auto row = clock_.measures.row_of(bpm.position);
            return row && is_replaced(*row);
        });
        std::vector<move_t> moves;
        bool complete = true;
        for_each_chart_position(chart_, [&](local_position_t& position, measure_chart_end_policy_t chart_end) {
            const auto old_row = clock_.measures.row_of(position, chart_end);
            const auto row = old_row ? new_row(*old_row) : std::nullopt;
            if (row) moves.push_back({&position, *row, chart_end});
            else complete = false;
        });
        return complete ? std::optional{std::move(moves)} : std::nullopt;
    }

    [[nodiscard]] auto bars() const -> std::vector<bar_t> {
        std::vector<bar_t> result;
        for (std::size_t index = 0; index < chart_.measures.size(); ++index) {
            const auto row = clock_.measures.entries[index].absolute_begin_row;
            if (!is_replaced(row)) result.push_back({*new_row(row), &chart_.measures[index]});
        }
        const auto end = *new_row(clock_.measures.total_rows);
        for (const auto& passage : passages_) {
            for (const auto& line : passage.lines) result.push_back({passage.new_first + line.first_row});
            // The rest of the measure that the passage ends in.
            if (passage.new_last() < end) result.push_back({passage.new_last()});
        }
        // Sources sort first, so an existing bar line wins over the end of a passage.
        std::ranges::stable_sort(result, {}, &bar_t::row);
        const auto repeated = std::ranges::unique(result, {}, &bar_t::row);
        result.erase(repeated.begin(), repeated.end());
        return result;
    }

    [[nodiscard]] auto rebuilt_measures() const -> std::vector<measure_chunk_t> {
        const auto divisions = chart_.divisions_per_standard_measure;
        const auto lines = bars();
        const auto end = *new_row(clock_.measures.total_rows);
        auto id = id_ceiling_t<measure_id_t>::from(chart_).maximum;
        std::vector<measure_chunk_t> result;
        result.reserve(lines.size());
        for (std::size_t index = 0; index < lines.size(); ++index) {
            const auto rows = (index + 1 < lines.size() ? lines[index + 1].row : end) - lines[index].row;
            measure_chunk_t measure{.id = measure_id_t{++id}, .definition = {.length = rows_to_fraction(rows, divisions)}};
            if (const auto* source = lines[index].source) {
                measure.id = source->id;
                if (validate_measure(divisions, source->definition).row_capacity == rows)
                    measure.definition = source->definition;
            }
            result.push_back(std::move(measure));
        }
        return result;
    }

    static void sort_by_row(measure_chunk_t& measure) {
        const auto row = [](const auto& object) { return object.position.row; };
        std::ranges::stable_sort(measure.notes, {}, row);
        std::ranges::stable_sort(measure.bgm_events, {}, row);
    }

    // A hold on a line that nearly stops time can lose its whole length to rounding.
    void lengthen_collapsed_holds(const measure_index_t& index) {
        for (auto& measure : chart_.measures)
            for (auto& note : measure.notes) {
                if (!note.end || *note.end != note.position) continue;
                if (const auto row = index.row_of(note.position))
                    if (const auto end = index.position_at(*row + 1)) note.end = *end;
            }
    }

    auto add_bpms(const measure_index_t& index) -> diagnostic_list_t {
        std::vector<std::uint64_t> timed_rows;
        for (const auto& bpm : chart_.bpms) timed_rows.push_back(index.row_of(bpm.position).value_or(0));
        std::ranges::sort(timed_rows);
        const auto add = [&](std::uint64_t row, signed_rational_t value) {
            chart_.bpms.push_back({.id = next_object_, .position = *index.position_at(row), .beats_per_minute = value});
            ++next_object_.value;
        };
        for (std::size_t place = 0; place < passages_.size(); ++place) {
            const auto& passage = passages_[place];
            std::optional<signed_rational_t> active;
            for (const auto& line : passage.lines) {
                if (active != line.beats_per_minute) add(passage.new_first + line.first_row, line.beats_per_minute);
                active = line.beats_per_minute;
            }
            const auto end = passage.new_last();
            const bool is_continued = place + 1 < passages_.size() && passages_[place + 1].new_first == end;
            if (end < index.total_rows && !is_continued && !std::ranges::binary_search(timed_rows, end))
                add(end, passage.bpm_after);
        }
        if (!timing_index_t::from(chart_, {.allow_bounded_clock = true}).value)
            return failure("The chart's timing would exceed the editor's limits.");
        return {};
    }

    chart_document_t& chart_;
    chart_clock_t clock_;
    object_id_t next_object_;
    std::vector<written_passage_t> passages_;
};

// The chart must reach the end of every passage.
auto extend_through(chart_document_t& chart, const chart_clock_t& clock, std::span<const timing_passage_t> passages)
    -> bool {
    std::uint64_t last{};
    for (const auto& passage : passages) {
        const auto end = clock.row_at(begin_seconds(passage) + length_seconds(passage));
        if (!end) return false;
        last = std::max(last, static_cast<std::uint64_t>(std::ceil(*end)));
    }
    return last < clock.measures.total_rows || extend_chart_to_row(chart, last);
}

} // namespace

auto write_timing_passages(chart_document_t& chart, std::span<const timing_passage_t> requested,
                           object_id_t first_id) -> diagnostic_list_t {
    if (requested.empty()) return {};
    if (auto errors = check_request(chart, requested); !errors.empty()) return errors;
    std::vector<timing_passage_t> passages(requested.begin(), requested.end());
    std::ranges::stable_sort(passages, {}, begin_seconds);

    auto clock = chart_clock_t::from(chart);
    if (!clock) return failure("The chart's timing is not valid.");
    if (begin_seconds(passages.front()) < *clock->seconds_at(0) - edge_tolerance_seconds)
        return failure("A timing passage starts before the chart's first measure.");
    if (!extend_through(chart, *clock, passages)) return failure("A timing passage ends past the editor's chart length.");
    const auto divisions = grid_for(chart, *clock, passages);
    if (!divisions) return failure("A timing passage has no place in the chart's timing.");
    if (*divisions != chart.divisions_per_standard_measure) {
        auto finer = redivision_plan_t::from(chart, *divisions);
        if (!finer.value.chart) return finer.diagnostics;
        chart = std::move(*finer.value.chart);
    }
    clock = chart_clock_t::from(chart);
    if (!clock) return failure("The chart's timing is not valid.");

    passage_rewrite_t rewrite{chart, std::move(*clock), first_id};
    if (auto errors = rewrite.plan(passages); !errors.empty()) return errors;
    return rewrite.apply();
}

} // namespace wormedit
