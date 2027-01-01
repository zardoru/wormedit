#include <wormedit/core/document_command_types.h>
#include "../core/checked_math.h"
#include <wormedit/core/timing.h>

#include "timing_internal.h"
#include "wide_math.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <set>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace wormedit {

using checked_math::checked_multiply;
using checked_math::magnitude;
using diagnostic_queries::has_errors;
using timing_arithmetic::subtract_exact;
using timing_arithmetic::try_normalize;
using timing_detail::error;
using timing_detail::positive_fraction;
using timing_detail::timing_fingerprint;
using timing_detail::warning;

namespace {

auto position_frame(const timing_index_t& timing, std::optional<std::uint64_t> row,
                    const preview_schedule_options_t& options,
                    std::vector<timing_diagnostic_t>& diagnostics,
                    std::optional<object_id_t> object) -> std::optional<std::uint64_t> {
    if (!row) {
        diagnostics.push_back(error(timing_error_code_t::position_out_of_range,
                                    "preview event lies outside chart geometry", object));
        return std::nullopt;
    }
    const auto query = timing.seconds_at(*row, timing_boundary_side_t::event);
    if (!query) {
        diagnostics.push_back(*query.error);
        diagnostics.back().object = object;
        return std::nullopt;
    }
    if (query.inside_warp) {
        return std::nullopt;
    }
    const auto frame = sample_frame_at(*query.seconds, options.sample_rate, options.rounding);
    if (!frame) {
        auto diagnostic = *frame.error;
        diagnostic.object = object;
        if (diagnostic.code == timing_error_code_t::negative_sample_frame) {
            diagnostic.severity = diagnostic_severity_t::warning;
        }
        diagnostics.push_back(std::move(diagnostic));
        return std::nullopt;
    }
    return frame.frame;
}

auto boundary_frame(const timing_index_t& timing, std::optional<std::uint64_t> row,
                    timing_boundary_side_t side, const preview_schedule_options_t& options,
                    std::vector<timing_diagnostic_t>& diagnostics, object_id_t object)
    -> std::optional<std::uint64_t> {
    if (!row) {
        diagnostics.push_back(error(timing_error_code_t::position_out_of_range,
                                    "timing discontinuity lies outside chart geometry", object));
        return std::nullopt;
    }
    const auto query = timing.seconds_at(*row, side);
    if (!query) {
        diagnostics.push_back(*query.error);
        diagnostics.back().object = object;
        return std::nullopt;
    }
    const auto frame = sample_frame_at(*query.seconds, options.sample_rate, options.rounding);
    if (!frame) {
        auto diagnostic = *frame.error;
        diagnostic.object = object;
        if (diagnostic.code == timing_error_code_t::negative_sample_frame) {
            diagnostic.severity = diagnostic_severity_t::warning;
        }
        diagnostics.push_back(std::move(diagnostic));
        return std::nullopt;
    }
    return frame.frame;
}

auto visual_draw_order(visual_event_kind_t kind) -> std::size_t {
    switch (kind) {
    case visual_event_kind_t::background:
        return 0;
    case visual_event_kind_t::poor:
        return 1;
    case visual_event_kind_t::layer:
        return 2;
    case visual_event_kind_t::layer2:
        return 3;
    case visual_event_kind_t::video:
        return 4;
    case visual_event_kind_t::storyboard:
        return 5;
    }
    return 5;
}

} // namespace

auto sample_frame_t::from(signed_rational_t seconds, std::uint32_t sample_rate,
                     sample_rounding_t rounding) -> sample_frame_outcome_t {
    const auto value = try_normalize(seconds);
    if (!value || sample_rate == 0) {
        return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::invalid_document,
                               "sample-frame conversion requires valid seconds and sample rate")});
    }
    if (value->numerator < 0) {
        return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::negative_sample_frame,
                               "event occurs before audio frame zero")});
    }
    auto numerator = magnitude(value->numerator);
    auto denominator = value->denominator;
    const auto divisor = std::gcd<std::uint64_t>(sample_rate, denominator);
    const auto reduced_rate = sample_rate / divisor;
    denominator /= divisor;
    const auto product = checked_multiply(numerator, reduced_rate);
    auto whole = std::uint64_t{};
    auto remainder = std::uint64_t{};
    if (product) {
        whole = *product / denominator;
        remainder = *product % denominator;
    } else {
        const auto quotient = wide_math::divide(
            wide_math::multiply(numerator, reduced_rate), {0, denominator});
        if (!wide_math::can_fit_u64(quotient.quotient)) {
            return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::arithmetic_overflow,
                                   "sample-frame conversion overflows")});
        }
        whole = quotient.quotient.low;
        remainder = quotient.remainder.low;
    }
    auto frame = whole;
    if (rounding == sample_rounding_t::ceil && remainder != 0) {
        if (frame == std::numeric_limits<std::uint64_t>::max()) {
            return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::arithmetic_overflow,
                                   "rounded sample frame overflows")});
        }
        ++frame;
    } else if (rounding == sample_rounding_t::nearest_ties_to_even && remainder != 0) {
        const auto complement = denominator - remainder;
        const bool round_up = remainder > complement || (remainder == complement && frame % 2 != 0);
        if (round_up) {
            if (frame == std::numeric_limits<std::uint64_t>::max()) {
                return std::unexpected(std::optional<timing_diagnostic_t>{error(timing_error_code_t::arithmetic_overflow,
                                       "rounded sample frame overflows")});
            }
            ++frame;
        }
    }
    return timing_query_value_t<sample_frame_t>::from(sample_frame_t{.frame = frame});
}

auto sample_frame_result_t::from(sample_frame_outcome_t&& outcome) -> sample_frame_result_t {
    if (outcome) return {.frame = outcome->value.frame, .error = std::move(outcome->metadata)};
    return {.frame = std::nullopt, .error = std::move(outcome.error())};
}

auto sample_frame_at(signed_rational_t seconds, std::uint32_t sample_rate,
                     sample_rounding_t rounding) -> sample_frame_result_t {
    return sample_frame_result_t::from(sample_frame_t::from(seconds, sample_rate, rounding));
}

auto preview_schedule_t::music_event_t::from(resource_id_t resource,
                                             std::uint64_t music_frame_count)
    -> std::optional<preview_schedule_t::music_event_t> {
    if (!resource || music_frame_count == 0) return std::nullopt;
    return preview_schedule_t::music_event_t{resource, 0, 0, music_frame_count};
}

auto preview_music_source_frame_at(const preview_schedule_t::music_event_t& music,
                                  std::uint64_t timeline_frame)
    -> std::optional<std::uint64_t> {
    if (timeline_frame < music.sample_frame ||
        timeline_frame - music.sample_frame >= music.frame_count ||
        timeline_frame - music.sample_frame >
            std::numeric_limits<std::uint64_t>::max() - music.source_start_frame)
        return std::nullopt;
    return music.source_start_frame + timeline_frame - music.sample_frame;
}

namespace {

struct preview_input_counts_t {
    std::size_t playable{};
    std::size_t bgm{};
    bool playable_overflow{};
    bool bgm_overflow{};
    std::unordered_set<std::uint64_t> canonical_linked_playable_ids;
};

using linked_playable_group_t = std::tuple<std::uint64_t, std::uint64_t, std::uint64_t, note_kind_t,
                                           bool, std::uint64_t, std::uint64_t>;

auto linked_group_for(const note_t& note) -> linked_playable_group_t {
    return {note.position.measure.value,
            note.position.row,
            note.lane.value,
            note.kind,
            note.end.has_value(),
            note.end ? note.end->measure.value : 0,
            note.end ? note.end->row : 0};
}

auto count_preview_note(const note_t& note, preview_schedule_options_t options,
                        std::set<linked_playable_group_t>& linked_groups,
                        preview_input_counts_t& counts) -> void {
    if ((!note.sound && !note.osu_hitsample) || (note.kind != note_kind_t::tap && note.kind != note_kind_t::hold &&
                        note.kind != note_kind_t::roll)) {
        return;
    }
    if (note.sound_channel_event && !linked_groups.insert(linked_group_for(note)).second) {
        return;
    }
    if (note.sound_channel_event) {
        counts.canonical_linked_playable_ids.insert(note.id.value);
    }
    if (counts.playable < options.maximum_playable_events) {
        ++counts.playable;
    } else {
        counts.playable_overflow = true;
    }
}

auto count_preview_inputs(const chart_document_t& chart, preview_schedule_options_t options)
    -> preview_input_counts_t {
    preview_input_counts_t counts;
    std::set<linked_playable_group_t> linked_playable_groups;
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) {
            count_preview_note(note, options, linked_playable_groups, counts);
        }
        for (const auto& bgm : measure.bgm_events) {
            if (!bgm.sound) {
                continue;
            }
            if (counts.bgm < options.maximum_bgm_events) {
                ++counts.bgm;
            } else {
                counts.bgm_overflow = true;
            }
        }
    }
    return counts;
}

struct preview_metronome_context_t {
    const chart_document_t& chart;
    const timing_index_t& timing;
    const measure_index_t& measures;
    const preview_schedule_options_t& options;
    preview_schedule_t& schedule;
    std::vector<timing_diagnostic_t>& diagnostics;
};

struct preview_event_context_t {
    const chart_document_t& chart;
    const timing_index_t& timing;
    const preview_schedule_options_t& options;
    const preview_input_counts_t& counts;
    const wormedit::measure_lookup_t& rows;
    preview_schedule_t& schedule;
    std::vector<timing_diagnostic_t>& diagnostics;
};

auto append_preview_note(preview_event_context_t& context, const note_t& note) -> bool {
    if ((!note.sound && !note.osu_hitsample) ||
        (note.kind != note_kind_t::tap && note.kind != note_kind_t::hold &&
         note.kind != note_kind_t::roll) ||
        (note.sound_channel_event &&
         !context.counts.canonical_linked_playable_ids.contains(note.id.value))) {
        return true;
    }
    const auto frame = position_frame(context.timing, context.rows.row_of(note.position),
                                      context.options, context.diagnostics, note.id);
    if (!frame) {
        return true;
    }
    if (context.schedule.playable.size() >= context.options.maximum_playable_events) {
        context.diagnostics.push_back(error(timing_error_code_t::capacity_exceeded,
                                            "playable preview queue exceeds its configured cap",
                                            note.id));
        return false;
    }
    context.schedule.playable.push_back({.sample_frame = *frame,
                                         .object = note.id,
                                         .resource = note.sound.value_or(resource_id_t{}),
                                         .lane = note.lane,
                                         .source_order = note.provenance.source_order});
    return true;
}

auto append_preview_bgm(preview_event_context_t& context, const bgm_event_t& bgm) -> bool {
    if (!bgm.sound) {
        return true;
    }
    const auto frame = position_frame(context.timing, context.rows.row_of(bgm.position),
                                      context.options, context.diagnostics, bgm.id);
    if (!frame) {
        return true;
    }
    if (context.schedule.bgm.size() >= context.options.maximum_bgm_events) {
        context.diagnostics.push_back(error(timing_error_code_t::capacity_exceeded,
                                            "BGM preview queue exceeds its configured cap",
                                            bgm.id));
        return false;
    }
    const auto lane =
        std::ranges::find(context.chart.bgm_source_lanes, bgm.source_lane, &bgm_source_lane_t::id);
    context.schedule.bgm.push_back({.sample_frame = *frame,
                                    .object = bgm.id,
                                    .resource = *bgm.sound,
                                    .source_order = lane == context.chart.bgm_source_lanes.end()
                                                        ? std::numeric_limits<std::size_t>::max()
                                                        : lane->source_order,
                                    .secondary_order = bgm.provenance.source_order});
    return true;
}

auto append_preview_bga(preview_event_context_t& context, const bga_event_t& bga) -> bool {
    const auto frame = position_frame(context.timing, context.rows.row_of(bga.position),
                                      context.options, context.diagnostics, bga.id);
    if (!frame) {
        return true;
    }
    if (context.schedule.bga.size() >= context.options.maximum_bga_events) {
        context.diagnostics.push_back(error(timing_error_code_t::capacity_exceeded,
                                            "BGA preview queue exceeds its configured cap",
                                            bga.id));
        return false;
    }
    context.schedule.bga.push_back({.sample_frame = *frame,
                                    .object = bga.id,
                                    .resource = bga.resource,
                                    .kind = bga.kind,
                                    .draw_order = visual_draw_order(bga.kind),
                                    .source_order = bga.provenance.source_order});
    return true;
}

auto append_preview_events(preview_event_context_t& context) -> bool {
    for (const auto& measure : context.chart.measures) {
        for (const auto& note : measure.notes) {
            if (!append_preview_note(context, note)) {
                return false;
            }
        }
        for (const auto& bgm : measure.bgm_events) {
            if (!append_preview_bgm(context, bgm)) {
                return false;
            }
        }
    }
    for (const auto& bga : context.chart.bga_events) {
        if (!append_preview_bga(context, bga)) {
            return false;
        }
    }
    return true;
}

auto append_layer_tick(preview_event_context_t& context, local_position_t position,
                       object_id_t object, const std::vector<layer_id_t>& layers) -> bool {
    if (layers.empty()) return true;
    if (context.schedule.layer_ticks.size() >= context.options.maximum_layer_tick_events) {
        context.diagnostics.push_back(error(timing_error_code_t::capacity_exceeded,
            "layer assist tick queue exceeds its configured cap", object));
        return false;
    }
    const auto frame = position_frame(context.timing, context.rows.row_of(position),
                                      context.options, context.diagnostics, object);
    if (frame) context.schedule.layer_ticks.push_back({*frame, layers});
    return true;
}

auto append_layer_ticks(preview_event_context_t& context) -> bool {
    if (!context.options.include_layer_ticks) return true;
    for (const auto& measure : context.chart.measures) {
        for (const auto& note : measure.notes) {
            const bool head = note.kind == note_kind_t::tap || note.kind == note_kind_t::hold ||
                              note.kind == note_kind_t::roll || note.kind == note_kind_t::lift;
            if (head && !append_layer_tick(context, note.position, note.id, note.semantic_layers))
                return false;
        }
        for (const auto& event : measure.bgm_events)
            if (!append_layer_tick(context, event.position, event.id, event.semantic_layers))
                return false;
    }
    return true;
}

auto append_all_preview_events(preview_event_context_t& context) -> bool {
    return append_preview_events(context) && append_layer_ticks(context);
}

auto metronome_accent_for(std::uint64_t pulse, bool compound) -> metronome_accent_t {
    return pulse == 0                   ? metronome_accent_t::measure
           : compound && pulse % 3 == 0 ? metronome_accent_t::group
                                        : metronome_accent_t::regular;
}

auto append_measure_metronome_pulses(preview_metronome_context_t& context,
                                     std::size_t measure_index, std::uint64_t pulses) -> bool {
    const auto& measure = context.chart.measures[measure_index];
    const auto& entry = context.measures.entries[measure_index];
    const auto step = measure.definition.meter
                          ? entry.row_capacity / pulses
                          : std::max<std::uint64_t>(1, context.chart.divisions_per_standard_measure / 4);
    const bool compound = measure.definition.meter && pulses > 3 && pulses % 3 == 0;
    for (std::uint64_t pulse = 0; pulse < pulses; ++pulse) {
        const auto row = entry.absolute_begin_row + pulse * step;
        const auto query = context.timing.seconds_at(row, timing_boundary_side_t::event);
        if (!query) {
            context.diagnostics.push_back(*query.error);
            continue;
        }
        if (query.inside_warp) {
            continue;
        }
        const auto frame =
            sample_frame_at(*query.seconds, context.options.sample_rate, context.options.rounding);
        if (!frame) {
            auto diagnostic = *frame.error;
            if (diagnostic.code == timing_error_code_t::negative_sample_frame) {
                diagnostic.severity = diagnostic_severity_t::warning;
            }
            context.diagnostics.push_back(std::move(diagnostic));
            continue;
        }
        if (context.schedule.metronome.size() >= context.options.maximum_metronome_events) {
            context.diagnostics.push_back(
                error(timing_error_code_t::capacity_exceeded,
                      "metronome preview queue exceeds its configured cap"));
            return false;
        }
        if (pulse > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            context.diagnostics.push_back(
                error(timing_error_code_t::arithmetic_overflow,
                      "metronome pulse index exceeds its signed representation"));
            return false;
        }
        context.schedule.metronome.push_back({.sample_frame = *frame.frame,
                                              .measure = measure.id,
                                              .pulse = static_cast<std::int64_t>(pulse),
                                              .accent = metronome_accent_for(pulse, compound)});
    }
    return true;
}

struct count_in_context_t {
    preview_metronome_context_t& preview;
    signed_rational_t pulse_seconds;
    signed_rational_t row_zero_seconds;
    std::uint64_t pulses;
    bool compound;
    bool reported_negative_time{};
};

auto append_count_in_pulse(count_in_context_t& context, std::uint64_t remaining) -> bool {
    const auto elapsed =
        timing_arithmetic::multiply(context.pulse_seconds, {static_cast<std::int64_t>(remaining), 1});
    const auto seconds =
        elapsed ? subtract_exact(context.row_zero_seconds, *elapsed) : std::nullopt;
    if (!seconds) {
        context.preview.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                                                    "count-in time exceeds exact timing range"));
        return false;
    }
    const auto frame = sample_frame_at(*seconds, context.preview.options.sample_rate,
                                       context.preview.options.rounding);
    if (!frame) {
        auto diagnostic = *frame.error;
        if (diagnostic.code == timing_error_code_t::negative_sample_frame) {
            if (!context.reported_negative_time) {
                diagnostic.severity = diagnostic_severity_t::warning;
                diagnostic.message =
                    "one or more count-in pulses precede audio frame zero and were omitted";
                context.preview.diagnostics.push_back(std::move(diagnostic));
                context.reported_negative_time = true;
            }
            return true;
        }
        context.preview.diagnostics.push_back(std::move(diagnostic));
        return true;
    }
    if (context.preview.schedule.metronome.size() >=
        context.preview.options.maximum_metronome_events) {
        context.preview.diagnostics.push_back(
            error(timing_error_code_t::capacity_exceeded,
                  "metronome preview queue exceeds its configured cap"));
        return false;
    }
    const auto signed_pulse = -static_cast<std::int64_t>(remaining);
    const auto remainder = magnitude(signed_pulse) % context.pulses;
    const auto pulse_in_measure = remainder == 0 ? 0 : context.pulses - remainder;
    context.preview.schedule.metronome.push_back(
        {.sample_frame = *frame.frame,
         .measure = context.preview.chart.measures.front().id,
         .pulse = signed_pulse,
         .accent = metronome_accent_for(pulse_in_measure, context.compound)});
    return true;
}

auto append_count_in_pulses(preview_metronome_context_t& context,
                            std::optional<std::uint64_t> pulses) -> bool {
    if (context.options.count_in_pulses == 0 || !pulses) {
        return true;
    }
    const auto& first_measure = context.chart.measures.front();
    const auto step = first_measure.definition.meter
                          ? context.measures.entries.front().row_capacity / *pulses
                          : std::max<std::uint64_t>(1, context.chart.divisions_per_standard_measure / 4);
    const auto row_zero = context.timing.seconds_at(0, timing_boundary_side_t::event);
    const auto initial_bpm = context.timing.rows.empty()
                                 ? std::optional<signed_rational_t>{}
                                 : try_normalize(context.timing.rows.front().effective_bpm);
    if (!row_zero || !initial_bpm || initial_bpm->numerator <= 0) {
        context.diagnostics.push_back(
            row_zero.error.value_or(error(timing_error_code_t::invalid_document,
                                          "count-in requires a valid positive BPM at row zero")));
        return false;
    }
    const auto pulse_seconds =
        positive_fraction({step, 240, initial_bpm->denominator},
                          {context.chart.divisions_per_standard_measure,
                           static_cast<std::uint64_t>(initial_bpm->numerator)});
    if (!pulse_seconds) {
        context.diagnostics.push_back(error(timing_error_code_t::arithmetic_overflow,
                                            "count-in pulse duration exceeds exact timing range"));
        return false;
    }
    const bool compound = first_measure.definition.meter && *pulses > 3 && *pulses % 3 == 0;
    auto count_in =
        count_in_context_t{context, *pulse_seconds, *row_zero.seconds, *pulses, compound};
    for (auto remaining = context.options.count_in_pulses; remaining > 0; --remaining) {
        if (!append_count_in_pulse(count_in, remaining)) {
            return false;
        }
    }
    return true;
}

auto metronome_pulse_count(const preview_metronome_context_t& context, std::size_t measure_index)
    -> std::optional<std::uint64_t> {
    const auto& measure = context.chart.measures[measure_index];
    const auto& entry = context.measures.entries[measure_index];
    auto pulses = std::uint64_t{4};
    if (measure.definition.meter) {
        pulses = measure.definition.meter->numerator;
    } else {
        const auto quarter_rows =
            std::max<std::uint64_t>(1, context.chart.divisions_per_standard_measure / 4);
        return entry.row_capacity / quarter_rows + (entry.row_capacity % quarter_rows != 0);
    }
    if (pulses == 0 || entry.row_capacity % pulses != 0) {
        return std::nullopt;
    }
    return pulses;
}

auto append_metronome(preview_metronome_context_t& context) -> bool {
    if (context.options.count_in_pulses != 0 &&
        !append_count_in_pulses(context, metronome_pulse_count(context, 0))) {
        return false;
    }
    for (std::size_t measure_index = 0; measure_index < context.chart.measures.size();
         ++measure_index) {
        const auto pulses = metronome_pulse_count(context, measure_index);
        if (!pulses) {
            context.diagnostics.push_back(
                error(timing_error_code_t::invalid_document,
                      "measure meter cannot produce exact metronome pulse rows"));
            continue;
        }
        if (!append_measure_metronome_pulses(context, measure_index, *pulses)) {
            return false;
        }
    }
    return true;
}

struct preview_discontinuity_context_t {
    const chart_document_t& chart;
    const timing_index_t& timing;
    const preview_schedule_options_t& options;
    const wormedit::measure_lookup_t& rows;
    preview_schedule_t& schedule;
    std::vector<timing_diagnostic_t>& diagnostics;
};

struct preview_timing_marker_t {
    local_position_t position;
    object_id_t object;
    std::size_t source_order;
    preview_discontinuity_kind_t kind;
    timing_boundary_side_t side;
};

auto append_timing_marker(preview_discontinuity_context_t& context, preview_timing_marker_t marker)
    -> void {
    const auto frame =
        boundary_frame(context.timing, context.rows.row_of(marker.position), marker.side,
                       context.options, context.diagnostics, marker.object);
    if (frame) {
        context.schedule.discontinuities.push_back({.sample_frame = *frame,
                                                    .kind = marker.kind,
                                                    .object = marker.object,
                                                    .source_order = marker.source_order,
                                                    .family_index = 0});
    }
}

auto append_chart_timing_markers(preview_discontinuity_context_t& context) -> void {
    for (const auto& bpm : context.chart.bpms) {
        const auto side =
            (context.schedule.discontinuity_profile == timing_discontinuity_profile_t::bms_legacy ||
             context.schedule.discontinuity_profile == timing_discontinuity_profile_t::bmson_1_0)
                ? timing_boundary_side_t::event
                : timing_boundary_side_t::before_delays;
        append_timing_marker(context, {bpm.position, bpm.id, bpm.provenance.source_order,
                                       preview_discontinuity_kind_t::bpm, side});
    }
    for (const auto& pause : context.chart.pauses) {
        const auto row = context.rows.row_of(pause.position);
        const auto row_state = row ? std::ranges::lower_bound(context.timing.rows, *row, {},
                                                              &timing_row_state_t::absolute_row)
                                   : context.timing.rows.end();
        if (row_state != context.timing.rows.end() && row_state->absolute_row == *row &&
            row_state->inside_warp) {
            continue;
        }
        const auto delay = pause.kind == pause_kind_t::delay;
        append_timing_marker(
            context,
            {pause.position, pause.id, pause.provenance.source_order,
             delay ? preview_discontinuity_kind_t::delay : preview_discontinuity_kind_t::stop,
             delay ? timing_boundary_side_t::before_delays : timing_boundary_side_t::event});
    }
}

template <class Event>
void append_preview_discontinuity_family(preview_schedule_t& schedule, const std::vector<Event>& events,
                                         preview_discontinuity_kind_t kind) {
    for (std::size_t index = 0; index < events.size(); ++index) {
        const auto& event = events[index];
        schedule.discontinuities.push_back({.sample_frame = event.sample_frame, .kind = kind,
                                            .object = event.object, .source_order = event.source_order,
                                            .family_index = index});
    }
}

void append_metronome_discontinuities(preview_schedule_t& schedule) {
    for (std::size_t index = 0; index < schedule.metronome.size(); ++index) {
        const auto& event = schedule.metronome[index];
        schedule.discontinuities.push_back({.sample_frame = event.sample_frame,
                                            .kind = preview_discontinuity_kind_t::metronome,
                                            .object = {}, .source_order = index, .family_index = index});
    }
}

struct preview_discontinuity_less_t {
    [[nodiscard]] static auto from(timing_discontinuity_profile_t profile) -> preview_discontinuity_less_t {
        return {.profile = profile};
    }
    [[nodiscard]] auto operator()(const preview_discontinuity_event_t& left,
                                  const preview_discontinuity_event_t& right) const -> bool {
        return left.sort_key(profile) < right.sort_key(profile);
    }
    timing_discontinuity_profile_t profile;
};


} // namespace

auto preview_schedule_t::from(const chart_document_t& chart, const timing_index_t& timing,
                            preview_schedule_options_t options) -> preview_schedule_outcome_t {
    preview_schedule_outcome_t result{};
    if (options.sample_rate == 0 ||
        timing.divisions_per_standard_measure != chart.divisions_per_standard_measure ||
        !is_valid_timing_discontinuity_profile(timing.discontinuity_profile)) {
        result.diagnostics.push_back(
            error(timing_error_code_t::invalid_document,
                  "preview schedule and timing index must use the same positive chart resolution"));
        return result;
    }
    const auto built_measures = measure_index_t::from(chart);
    if (!built_measures) {
        result.diagnostics.push_back(error(timing_error_code_t::invalid_document,
                                           "preview chart measure geometry is invalid"));
        return result;
    }
    const auto& measures = *built_measures;
    if (measures.total_rows != timing.total_rows) {
        result.diagnostics.push_back(error(timing_error_code_t::invalid_document,
                                           stale_action_message("Preview timing index")));
        return result;
    }
    if (timing.source_fingerprint != timing_fingerprint(chart)) {
        result.diagnostics.push_back(error(timing_error_code_t::invalid_document,
                                           stale_action_message("Preview timing index")));
        return result;
    }
    preview_schedule_t schedule{.sample_rate = options.sample_rate,
                                .discontinuity_profile = timing.discontinuity_profile,
                                .playable = {},
                                .bgm = {},
                                .bga = {},
                                .metronome = {},
                                .discontinuities = {}};
    const auto input_counts = count_preview_inputs(chart, options);
    if (input_counts.playable_overflow || input_counts.bgm_overflow ||
        chart.bga_events.size() > options.maximum_bga_events ||
        (options.include_metronome && chart.measures.size() > options.maximum_metronome_events)) {
        result.diagnostics.push_back(
            error(timing_error_code_t::capacity_exceeded,
                  "preview input count exceeds a configured queue construction cap"));
        return result;
    }
    if (options.include_metronome && options.count_in_pulses > options.maximum_metronome_events) {
        result.diagnostics.push_back(
            error(timing_error_code_t::capacity_exceeded,
                  "count-in exceeds the metronome queue construction cap"));
        return result;
    }
    schedule.playable.reserve(input_counts.playable);
    schedule.bgm.reserve(input_counts.bgm);
    schedule.bga.reserve(std::min(chart.bga_events.size(), options.maximum_bga_events));
    const auto row_lookup = wormedit::measure_lookup_t::from(measures);

    auto event_context = preview_event_context_t{
        chart, timing, options, input_counts, row_lookup, schedule, result.diagnostics};
    if (!append_all_preview_events(event_context)) {
        return result;
    }

    if (options.include_metronome) {
        auto metronome_context = preview_metronome_context_t{chart,   timing,   measures,
                                                             options, schedule, result.diagnostics};
        if (!append_metronome(metronome_context)) {
            return result;
        }
    }

    if (schedule.playable.size() > options.maximum_playable_events ||
        schedule.bgm.size() > options.maximum_bgm_events ||
        schedule.bga.size() > options.maximum_bga_events ||
        schedule.metronome.size() > options.maximum_metronome_events) {
        result.diagnostics.push_back(error(timing_error_code_t::capacity_exceeded,
                                           "preview event count exceeds a configured queue cap"));
    }
    if (has_errors(result.diagnostics)) {
        return result;
    }

    std::ranges::stable_sort(schedule.playable, {}, &preview_audio_event_t::playable_sort_key);
    std::ranges::stable_sort(schedule.bgm, {}, &preview_audio_event_t::bgm_sort_key);
    std::ranges::stable_sort(schedule.bga, {}, &preview_visual_event_t::sort_key);
    std::ranges::stable_sort(schedule.metronome, {}, &preview_metronome_event_t::sample_frame);

    const auto activation_count = schedule.playable.size() + schedule.bgm.size() +
                                  schedule.bga.size() + schedule.metronome.size();
    if (activation_count > options.maximum_discontinuity_events ||
        chart.bpms.size() > options.maximum_discontinuity_events - activation_count ||
        chart.pauses.size() >
            options.maximum_discontinuity_events - activation_count - chart.bpms.size()) {
        result.diagnostics.push_back(
            error(timing_error_code_t::capacity_exceeded,
                  "preview discontinuity stream exceeds its configured cap"));
        return result;
    }
    schedule.discontinuities.reserve(activation_count + chart.bpms.size() + chart.pauses.size());
    append_preview_discontinuity_family(schedule, schedule.playable, preview_discontinuity_kind_t::playable);
    append_preview_discontinuity_family(schedule, schedule.bgm, preview_discontinuity_kind_t::bgm);
    append_preview_discontinuity_family(schedule, schedule.bga, preview_discontinuity_kind_t::bga);
    append_metronome_discontinuities(schedule);
    auto discontinuity_context = preview_discontinuity_context_t{
        chart, timing, options, row_lookup, schedule, result.diagnostics};
    append_chart_timing_markers(discontinuity_context);
    std::ranges::stable_sort(schedule.discontinuities,
        preview_discontinuity_less_t::from(schedule.discontinuity_profile));
    if (has_errors(result.diagnostics)) {
        return result;
    }
    result.value = std::move(schedule);
    return result;
}

auto preview_schedule_result_t::from(preview_schedule_outcome_t&& outcome) -> preview_schedule_result_t {
    return {.schedule = std::move(outcome.value), .diagnostics = std::move(outcome.diagnostics)};
}

auto build_preview_schedule(const chart_document_t& chart, const timing_index_t& timing,
                            preview_schedule_options_t options) -> preview_schedule_result_t {
    return preview_schedule_result_t::from(preview_schedule_t::from(chart, timing, options));
}

} // namespace wormedit
