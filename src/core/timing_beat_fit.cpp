#include <wormedit/core/rational.h>
#include <wormedit/core/timing.h>

#include "timing_internal.h"

#include <algorithm>
#include <utility>

namespace wormedit {

using timing_arithmetic::subtract_exact;
using timing_detail::error;
using timing_detail::positive_fraction;

namespace {

// A change on the beat itself only sets the tempo after it, so it does not affect the fit.
auto is_selected_bpm_last_before_beat(const chart_document_t& chart,
                                      const measure_index_t& measures, object_id_t selected,
                                      std::uint64_t anchor_row, std::uint64_t beat_row) -> bool {
    for (const auto& event : chart.bpms) {
        if (event.id == selected) {
            continue;
        }
        const auto row = measures.row_of(event.position);
        if (!row || (*row >= anchor_row && *row < beat_row)) {
            return false;
        }
    }
    return true;
}

auto is_locked_anchors_preserved(const chart_document_t& chart, const measure_index_t& measures,
                              const timing_index_t& fitted, std::uint64_t anchor_row,
                              std::uint32_t sample_rate) -> bool {
    for (const auto& anchor : chart.timing_anchors) {
        if (!anchor.locked) {
            continue;
        }
        const auto row = measures.row_of(anchor.position);
        if (!row || *row < anchor_row) {
            continue;
        }
        const auto at = fitted.seconds_at(*row);
        const auto frame =
            at ? sample_frame_at(*at.seconds, sample_rate, sample_rounding_t::nearest_ties_to_even)
               : sample_frame_result_t{};
        if (!frame || *frame.frame != anchor.source_sample_frame) {
            return false;
        }
    }
    return true;
}

struct beat_fit_selection_t {
    std::size_t selected_index{};
    std::uint64_t anchor_row{};
    std::uint64_t beat_row{};
};

auto beat_fit_selection(const chart_document_t& chart, const measure_index_t& measures,
                        object_id_t bpm_event, local_position_t beat)
    -> std::variant<beat_fit_selection_t, timing_diagnostic_t> {
    const auto selected = std::ranges::find(chart.bpms, bpm_event, &bpm_event_t::id);
    if (!bpm_event || selected == chart.bpms.end() ||
        std::ranges::count(chart.bpms, bpm_event, &bpm_event_t::id) != 1) {
        return error(timing_error_code_t::invalid_fit, "beat fit requires one selected BPM event");
    }
    const auto anchor_row = measures.row_of(selected->position);
    const auto beat_row = measures.row_of(beat);
    if (!anchor_row || !beat_row || *anchor_row >= *beat_row) {
        return error(timing_error_code_t::position_out_of_range,
                     "fitted beat must follow the selected BPM event");
    }
    if (!is_selected_bpm_last_before_beat(chart, measures, bpm_event, *anchor_row, *beat_row)) {
        return error(timing_error_code_t::invalid_fit,
                     "another BPM change lies between the selected one and the beat");
    }
    return beat_fit_selection_t{static_cast<std::size_t>(selected - chart.bpms.begin()),
                                *anchor_row, *beat_row};
}

auto candidate_beat_time(chart_document_t& candidate, const beat_fit_selection_t& selected,
                         std::int64_t bpm) -> std::optional<signed_rational_t> {
    candidate.bpms[selected.selected_index].beats_per_minute = {bpm, 1};
    const auto built = timing_index_t::from(candidate, {.allow_bounded_clock = true});
    if (!built.value) {
        return std::nullopt;
    }
    const auto end = (*built.value).seconds_at(selected.beat_row);
    return end ? end.seconds : std::nullopt;
}

// The beat's time is a fixed part plus a part inversely proportional to the fitted BPM; its times
// at 60 and 120 BPM separate the two.
struct beat_fit_times_t {
    signed_rational_t at_sixty;
    signed_rational_t at_one_twenty;
    signed_rational_t target;
};

// A BPM beyond this denominator leaves no headroom to time its own segment.
constexpr std::uint64_t maximum_fitted_bpm_denominator = 1'000'000'000;

auto exact_fitted_bpm(const beat_fit_times_t& times) -> beat_interval_fit_outcome_t {
    const auto varying = subtract_exact(times.at_sixty, times.at_one_twenty);
    const auto scaled = varying ? timing_arithmetic::multiply(*varying, {120, 1}) : std::nullopt;
    const auto twice_fast = timing_arithmetic::multiply(times.at_one_twenty, {2, 1});
    const auto fixed = twice_fast ? subtract_exact(*twice_fast, times.at_sixty) : std::nullopt;
    const auto available = fixed ? subtract_exact(times.target, *fixed) : std::nullopt;
    if (!scaled || !available) {
        return std::unexpected(error(timing_error_code_t::arithmetic_overflow,
                                     "beat fit exceeds exact rational arithmetic bounds"));
    }
    if (scaled->numerator <= 0 || available->numerator <= 0) {
        return std::unexpected(error(timing_error_code_t::invalid_fit,
                                     "target frame leaves no positive BPM interval"));
    }
    const auto bpm =
        positive_fraction({static_cast<std::uint64_t>(scaled->numerator), available->denominator},
                          {scaled->denominator, static_cast<std::uint64_t>(available->numerator)});
    if (!bpm || bpm->numerator <= 0 || bpm->denominator > maximum_fitted_bpm_denominator) {
        return std::unexpected(error(timing_error_code_t::arithmetic_overflow,
                                     "fitted BPM exceeds exact rational arithmetic bounds"));
    }
    return *bpm;
}

// Earlier fits leave BPMs whose denominators share no factors, so a later exact solution can
// overflow. This one has a small denominator and still lands within the target frame.
auto rounded_fitted_bpm(const beat_fit_times_t& times) -> beat_interval_fit_outcome_t {
    const auto at_sixty = to_long_double(times.at_sixty);
    const auto at_one_twenty = to_long_double(times.at_one_twenty);
    const auto available = to_long_double(times.target) - (2.0L * at_one_twenty - at_sixty);
    const auto scaled = (at_sixty - at_one_twenty) * 120.0L;
    if (scaled <= 0.0L || available <= 0.0L) {
        return std::unexpected(error(timing_error_code_t::invalid_fit,
                                     "target frame leaves no positive BPM interval"));
    }
    const auto bpm = rationalized_value_t::from(static_cast<double>(scaled / available));
    if (!bpm || bpm->value.numerator > timing_arithmetic::positive_limit) {
        return std::unexpected(error(timing_error_code_t::arithmetic_overflow,
                                     "fitted BPM exceeds rational arithmetic bounds"));
    }
    return signed_rational_t{static_cast<std::int64_t>(bpm->value.numerator),
                             bpm->value.denominator};
}

auto fitted_bpm_through(const beat_fit_times_t& times) -> beat_interval_fit_outcome_t {
    auto exact = exact_fitted_bpm(times);
    if (exact || exact.error().code != timing_error_code_t::arithmetic_overflow) return exact;
    return rounded_fitted_bpm(times);
}

} // namespace

auto beat_interval_fit_result_t::from(beat_interval_fit_outcome_t&& outcome) -> beat_interval_fit_result_t {
    if (!outcome) return {.error = std::move(outcome.error())};
    return {.beats_per_minute = *outcome};
}

namespace {

auto build_beat_interval_fit(const chart_document_t& chart, object_id_t bpm_event, local_position_t beat,
                       std::uint64_t target_sample_frame, std::uint32_t sample_rate)
    -> beat_interval_fit_outcome_t {
    if (sample_rate == 0 || target_sample_frame > timing_arithmetic::positive_limit) {
        return std::unexpected(error(timing_error_code_t::invalid_fit,
                      "beat fit requires a representable target source frame and sample rate"));
    }
    const auto measure_build = measure_index_t::from(chart);
    if (!measure_build) {
        return std::unexpected(error(timing_error_code_t::invalid_document,
                      "beat fit requires valid chart measure geometry"));
    }
    const auto& measures = *measure_build;
    const auto selection = beat_fit_selection(chart, measures, bpm_event, beat);
    if (const auto* failure = std::get_if<timing_diagnostic_t>(&selection)) {
        return std::unexpected(*failure);
    }
    const auto& selected = std::get<beat_fit_selection_t>(selection);
    if (!timing_index_t::from(chart, {.allow_bounded_clock = true}).value) {
        return std::unexpected(error(timing_error_code_t::invalid_document,
                      "beat fit requires a valid timing index"));
    }
    auto candidate = chart;
    const auto at_sixty = candidate_beat_time(candidate, selected, 60);
    const auto at_one_twenty = candidate_beat_time(candidate, selected, 120);
    if (!at_sixty || !at_one_twenty) {
        return std::unexpected(error(timing_error_code_t::arithmetic_overflow,
                      "beat fit exceeds timing clock bounds"));
    }
    const auto fitted_bpm = fitted_bpm_through(
        {*at_sixty, *at_one_twenty,
         {static_cast<std::int64_t>(target_sample_frame), sample_rate}});
    if (!fitted_bpm) return fitted_bpm;
    candidate.bpms[selected.selected_index].beats_per_minute = *fitted_bpm;
    const auto fitted_build = timing_index_t::from(candidate, {.allow_bounded_clock = true});
    if (!fitted_build.value) {
        return std::unexpected(error(timing_error_code_t::invalid_fit,
                      "fitted BPM does not produce a valid timing index"));
    }
    const auto fitted_beat = (*fitted_build.value).seconds_at(selected.beat_row);
    const auto fitted_frame =
        fitted_beat ? sample_frame_at(*fitted_beat.seconds, sample_rate,
                                      sample_rounding_t::nearest_ties_to_even)
                    : sample_frame_result_t{};
    if (!fitted_frame || *fitted_frame.frame != target_sample_frame) {
        return std::unexpected(error(timing_error_code_t::invalid_fit,
                      "fitted BPM does not reach the target frame"));
    }
    if (!is_locked_anchors_preserved(chart, measures, *fitted_build.value, selected.anchor_row,
                                  sample_rate)) {
        return std::unexpected(error(timing_error_code_t::locked_anchor_conflict,
                      "beat fit would move a locked timing anchor"));
    }
    return *fitted_bpm;
}
} // namespace

auto beat_interval_fit_result_t::from(const chart_document_t& chart, object_id_t bpm_event,
    local_position_t beat, std::uint64_t target_sample_frame, std::uint32_t sample_rate)
    -> beat_interval_fit_outcome_t {
    return build_beat_interval_fit(chart, bpm_event, beat, target_sample_frame, sample_rate);
}

auto fit_beat_interval(const chart_document_t& chart, object_id_t bpm_event, local_position_t beat,
    std::uint64_t target_sample_frame, std::uint32_t sample_rate) -> beat_interval_fit_result_t {
    return beat_interval_fit_result_t::from(beat_interval_fit_result_t::from(chart, bpm_event, beat,
        target_sample_frame, sample_rate));
}

} // namespace wormedit
