#include "checked_math.h"
#include "timing_arithmetic.h"
#include <wormedit/core/audio_slicer.h>

#include "wide_math.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <utility>

namespace wormedit {
namespace {

using wide_math::u128_t;

constexpr std::uint64_t maximum_bpm_numerator = 1ULL << 40;
constexpr std::uint64_t maximum_denominator = 1ULL << 20;
constexpr std::uint64_t maximum_offset_numerator = 1ULL << 50;
constexpr std::uint64_t maximum_source_frames = 1ULL << 36;
constexpr std::uint32_t maximum_division = 1024;
constexpr std::uint32_t maximum_sample_rate = 1U << 19;

struct grid_t {
    [[nodiscard]] static auto from(const audio_slicer_request_t& request) -> std::optional<grid_t>;

    // frame(k) = max(0, round((step * k - lead) / denominator)), all exact.
    u128_t step;
    u128_t lead;
    u128_t denominator;
};

using checked_math::checked_multiply;
using timing_arithmetic::subtract_exact;

auto product(std::initializer_list<std::uint64_t> factors) -> std::optional<u128_t> {
    u128_t result{0, 1};
    for (const auto factor : factors) {
        const auto next = checked_multiply(result, factor);
        if (!next) return std::nullopt;
        result = *next;
    }
    return result;
}

auto validate(const audio_slicer_request_t& request) -> std::vector<audio_slicer_diagnostic_t> {
    using code_t = audio_slicer_error_code_t;
    std::vector<audio_slicer_diagnostic_t> out;
    const auto add = [&](code_t code, const char* message) { out.push_back({code, message}); };
    const auto& bpm = request.beats_per_minute;
    if (bpm.numerator == 0 || bpm.numerator > maximum_bpm_numerator || bpm.denominator == 0 ||
        bpm.denominator > maximum_denominator)
        add(code_t::invalid_tempo, "tempo must be a positive rational within the supported range");
    if (request.division == 0 || request.division > maximum_division)
        add(code_t::invalid_division, "division must be between 1 and 1024");
    const auto& offset = request.offset_seconds;
    const auto magnitude = offset.numerator < 0 ? static_cast<std::uint64_t>(-(offset.numerator + 1)) + 1U
                                                : static_cast<std::uint64_t>(offset.numerator);
    if (offset.denominator == 0 || offset.denominator > maximum_denominator ||
        magnitude > maximum_offset_numerator)
        add(code_t::invalid_offset, "offset is out of range");
    if (request.sample_rate == 0 || request.sample_rate > maximum_sample_rate)
        add(code_t::invalid_sample_rate, "sample rate is out of range");
    if (request.source_frames == 0 || request.source_frames > maximum_source_frames)
        add(code_t::invalid_source_length, "source length is zero or too long");
    return out;
}

// Slice length in seconds is 60 * bpm_den / (bpm_num * division); it must cover
// at least one frame so every slice is non-empty and the skip count is bounded.
auto is_slice_covering_frame(const audio_slicer_request_t& request) -> bool {
    const auto& bpm = request.beats_per_minute;
    return 60ULL * bpm.denominator * request.sample_rate >=
               bpm.numerator * static_cast<std::uint64_t>(request.division);
}

auto grid_t::from(const audio_slicer_request_t& request) -> std::optional<grid_t> {
    const auto& bpm = request.beats_per_minute;
    const auto& offset = request.offset_seconds;
    const auto step = product({request.sample_rate, 60, bpm.denominator, offset.denominator});
    const auto denominator = product({offset.denominator, bpm.numerator, request.division});
    if (!step || !denominator) return std::nullopt;
    // Positive offsets move boundary 0 forward; negative ones move it back.
    const auto magnitude = offset.numerator < 0
                               ? static_cast<std::uint64_t>(-(offset.numerator + 1)) + 1U
                               : static_cast<std::uint64_t>(offset.numerator);
    const auto offset_part = product({request.sample_rate, magnitude, bpm.numerator, request.division});
    if (!offset_part) return std::nullopt;
    return grid_t{*step, offset.numerator < 0 ? *offset_part : u128_t{}, *denominator};
}


auto round_quotient(const wide_math::divmod_t& division, const u128_t& denominator,
                    sample_rounding_t rounding) -> std::uint64_t {
    auto quotient = division.quotient.low;
    const auto has_remainder = division.remainder != u128_t{};
    if (rounding == sample_rounding_t::ceil) {
        quotient += has_remainder ? 1U : 0U;
    } else if (rounding == sample_rounding_t::nearest_ties_to_even && has_remainder) {
        const auto doubled = u128_t{(division.remainder.high << 1) | (division.remainder.low >> 63),
                                    division.remainder.low << 1};
        const bool above = wide_math::u128_less(denominator, doubled);
        const bool tie = doubled == denominator;
        quotient += (above || (tie && (quotient & 1U) != 0)) ? 1U : 0U;
    }
    return quotient;
}

// `offset` is the signed offset in frames*denominator: positive offsets add to
// the boundary, negative ones subtract. Boundaries at or below zero clamp to 0.
auto boundary_frame(const grid_t& grid, const audio_slicer_request_t& request,
                    std::uint64_t index, const u128_t& positive_offset) -> std::uint64_t {
    const auto steps = checked_multiply(grid.step, index);
    if (!steps) return request.source_frames;
    u128_t total = *steps;
    if (grid.lead != u128_t{}) {
        if (!wide_math::u128_less(grid.lead, total)) return 0;
        total = wide_math::subtract(total, grid.lead);
    } else {
        total = u128_t{total.high + (total.low + positive_offset.low < total.low ? 1U : 0U) +
                           positive_offset.high,
                       total.low + positive_offset.low};
    }
    const auto division = wide_math::divide(total, grid.denominator);
    if (!wide_math::can_fit_u64(division.quotient)) return request.source_frames;
    return std::min(round_quotient(division, grid.denominator, request.rounding),
                    request.source_frames);
}

} // namespace

auto audio_slice_plan_t::from(const audio_slicer_request_t& request) -> audio_slicer_outcome_t {
    audio_slicer_outcome_t result;
    result.diagnostics = validate(request);
    if (!result.diagnostics.empty()) return result;
    if (!is_slice_covering_frame(request)) {
        result.diagnostics.push_back({audio_slicer_error_code_t::slice_shorter_than_one_frame,
                                      "slices must be at least one frame long"});
        return result;
    }
    const auto grid = grid_t::from(request);
    if (!grid) {
        result.diagnostics.push_back(
            {audio_slicer_error_code_t::invalid_offset, "offset is out of range"});
        return result;
    }
    const auto& offset = request.offset_seconds;
    u128_t positive_offset{};
    if (offset.numerator > 0) {
        positive_offset = *product({request.sample_rate, static_cast<std::uint64_t>(offset.numerator),
                                    request.beats_per_minute.numerator, request.division});
    }
    // The first index whose boundary is not before zero; earlier ones clamp to 0.
    std::uint64_t index = 0;
    if (grid->lead != u128_t{}) {
        const auto skipped = wide_math::divide(grid->lead, grid->step).quotient;
        if (!wide_math::can_fit_u64(skipped)) {
            result.diagnostics.push_back(
                {audio_slicer_error_code_t::invalid_offset, "offset is out of range"});
            return result;
        }
        index = skipped.low;
    }
    std::uint64_t previous = 0;
    if (positive_offset != u128_t{} && request.include_lead_in) {
        const auto first = boundary_frame(*grid, request, index, positive_offset);
        if (first > 0) {
            result.value.ranges.push_back({0, first});
            previous = first;
        }
    } else if (positive_offset != u128_t{}) {
        previous = boundary_frame(*grid, request, index, positive_offset);
    }
    while (previous < request.source_frames) {
        const auto next = boundary_frame(*grid, request, ++index, positive_offset);
        if (next <= previous) continue;
        if (result.value.ranges.size() >= request.maximum_slices) {
            result.value.ranges.clear();
            result.diagnostics.push_back({audio_slicer_error_code_t::capacity_exceeded,
                                          "the grid produces more slices than allowed"});
            return result;
        }
        result.value.ranges.push_back({previous, next});
        previous = next;
    }
    return result;
}

namespace {

auto validate(const chart_slicer_request_t& request) -> std::vector<audio_slicer_diagnostic_t> {
    using code_t = audio_slicer_error_code_t;
    std::vector<audio_slicer_diagnostic_t> out;
    if (request.division == 0 || request.division > maximum_division)
        out.push_back({code_t::invalid_division, "division must be between 1 and 1024"});
    if (request.sample_rate == 0 || request.sample_rate > maximum_sample_rate)
        out.push_back({code_t::invalid_sample_rate, "sample rate is out of range"});
    if (request.source_frames == 0 || request.source_frames > maximum_source_frames)
        out.push_back({code_t::invalid_source_length, "source length is out of range"});
    if (request.timing.divisions_per_standard_measure == 0 || request.measures.entries.empty())
        out.push_back({code_t::invalid_tempo, "the chart has no usable timing"});
    return out;
}

// Collects cuts in time order. A cut at or before the previous one (a warp, or a step shorter
// than a frame) adds nothing.
class cut_collector_t {
  public:
    explicit cut_collector_t(const chart_slicer_request_t& request) : request_(request) {}

    // False once the source is covered or the plan is full.
    auto add(std::uint64_t frame) -> bool {
        if (frame <= previous_) return true;
        const auto end = std::min(frame, request_.source_frames);
        if (ranges_.size() >= request_.maximum_slices) return false;
        ranges_.push_back({previous_, end});
        previous_ = end;
        return previous_ < request_.source_frames;
    }
    [[nodiscard]] auto finish() -> audio_slicer_outcome_t {
        audio_slicer_outcome_t result;
        if (previous_ < request_.source_frames)
            result.diagnostics.push_back({audio_slicer_error_code_t::capacity_exceeded,
                                          "the grid produces more slices than allowed"});
        else result.value.ranges = std::move(ranges_);
        return result;
    }

  private:
    const chart_slicer_request_t& request_;
    std::vector<audio_slice_range_t> ranges_;
    std::uint64_t previous_{};
};

// Visits the chart's grid of `division` steps per whole note as (source frame, measure, step),
// each measure starting it again. Stops and returns false once the visitor does.
template <typename Visit>
auto visit_chart_grid(const chart_slicer_request_t& request, std::uint32_t division,
                      signed_rational_t source_start, Visit visit) -> bool {
    const auto resolution = request.timing.divisions_per_standard_measure;
    for (std::uint64_t index = 0; index < request.measures.entries.size(); ++index) {
        const auto& measure = request.measures.entries[index];
        for (std::uint64_t step = 0;; ++step) {
            const auto scaled = step * resolution;
            if (scaled / division >= measure.row_capacity) break;
            const auto row = measure.absolute_begin_row + scaled / division;
            const auto time = request.timing.seconds_at(exact_chart_row_t{row, {scaled % division, division}});
            const auto elapsed = time ? subtract_exact(*time.seconds, source_start) : std::nullopt;
            const auto frame = elapsed ? sample_frame_at(*elapsed, request.sample_rate).frame : std::nullopt;
            // A step before the source starts has no frame.
            if (frame && !visit(*frame, index, step)) return false;
        }
    }
    return true;
}

// The same past the chart's end, in standard measures at the last tempo.
template <typename Visit>
void visit_tail_grid(const chart_slicer_request_t& request, std::uint32_t division,
                     signed_rational_t source_start, Visit visit) {
    const auto end = request.timing.seconds_at_approx(request.timing.total_rows,
                                                      chart_end_policy_t::extrapolate_tail);
    const auto row_seconds = request.timing.tail_seconds_per_row();
    if (!end || !row_seconds) return;
    const auto length = *row_seconds * static_cast<double>(request.timing.divisions_per_standard_measure) /
                        division * request.sample_rate;
    if (length < 1.0) return;
    const auto start = static_cast<double>(source_start.numerator) / static_cast<double>(source_start.denominator);
    for (std::uint64_t index = 0;; ++index) {
        const auto frame = (*end - start) * request.sample_rate + static_cast<double>(index) * length;
        if (frame >= 0.0 && !visit(static_cast<std::uint64_t>(std::llround(frame)),
                                   request.measures.entries.size() + index / division, index % division)) return;
    }
}

template <typename Visit>
void visit_grid(const chart_slicer_request_t& request, std::uint32_t division, signed_rational_t source_start,
                Visit visit) {
    if (visit_chart_grid(request, division, source_start, visit))
        visit_tail_grid(request, division, source_start, visit);
}

// When the source starts to play; nothing when that row has no time.
auto source_start_of(const chart_slicer_request_t& request) -> std::optional<signed_rational_t> {
    if (!request.source_row) return signed_rational_t{0, 1};
    return request.timing.seconds_at(*request.source_row).seconds;
}

// The timing must have rows.
auto frames_per_measure_at(const chart_slicer_request_t& request) -> double {
    const auto& rows = request.timing.rows;
    const auto after = std::ranges::upper_bound(rows, request.source_row.value_or(0), {}, &timing_row_state_t::absolute_row);
    const auto& state = after == rows.begin() ? *after : *std::prev(after);
    if (state.effective_bpm.numerator <= 0) return 0.0;
    return 240.0 * static_cast<double>(state.effective_bpm.denominator) /
           static_cast<double>(state.effective_bpm.numerator) * request.sample_rate;
}

constexpr std::uint32_t beats_per_measure = 4;
// Far more lines than a song has beats; a tiny typed tempo step cannot fill memory.
constexpr std::size_t maximum_grid_lines = 50'000;

} // namespace

auto audio_slice_plan_t::from(const chart_slicer_request_t& request) -> audio_slicer_outcome_t {
    if (auto diagnostics = validate(request); !diagnostics.empty())
        return {.value = {}, .diagnostics = std::move(diagnostics)};
    const auto source_start = source_start_of(request);
    if (!source_start)
        return {.value = {}, .diagnostics = {{audio_slicer_error_code_t::invalid_offset,
                                              "the source starts outside the chart's timing"}}};
    cut_collector_t cuts{request};
    visit_grid(request, request.division, *source_start,
               [&cuts](std::uint64_t frame, std::uint64_t, std::uint64_t) { return cuts.add(frame); });
    return cuts.finish();
}

auto source_grid_t::from(const chart_slicer_request_t& request) -> source_grid_t {
    if (!validate(request).empty() || request.timing.rows.empty()) return {};
    const auto source_start = source_start_of(request);
    if (!source_start) return {};
    source_grid_t grid{.frames_per_measure = frames_per_measure_at(request)};
    visit_grid(request, beats_per_measure, *source_start,
        [&](std::uint64_t frame, std::uint64_t measure, std::uint64_t beat) {
            if (frame >= request.source_frames || grid.lines.size() >= maximum_grid_lines) return false;
            grid.lines.push_back({frame, beat == 0 ? std::optional{measure} : std::nullopt});
            return true;
        });
    return grid;
}

auto source_grid_t::from(const audio_slicer_request_t& request) -> source_grid_t {
    if (!validate(request).empty()) return {};
    const auto beat = 60.0 * static_cast<double>(request.beats_per_minute.denominator) /
                      static_cast<double>(request.beats_per_minute.numerator) * request.sample_rate;
    if (beat < 1.0) return {};
    const auto offset = static_cast<double>(request.offset_seconds.numerator) /
                        static_cast<double>(request.offset_seconds.denominator) * request.sample_rate;
    source_grid_t grid{.frames_per_measure = beat * beats_per_measure};
    // Beats before the source keep their numbers: an early offset starts inside a later measure.
    const auto first = offset < 0.0 ? static_cast<std::uint64_t>(std::ceil(-offset / beat)) : 0U;
    for (auto index = first; grid.lines.size() < maximum_grid_lines; ++index) {
        const auto frame = std::max(0.0, std::round(offset + static_cast<double>(index) * beat));
        if (frame >= static_cast<double>(request.source_frames)) break;
        grid.lines.push_back({static_cast<std::uint64_t>(frame),
                              index % beats_per_measure == 0 ? std::optional{index / beats_per_measure} : std::nullopt});
    }
    return grid;
}

} // namespace wormedit
