#include "stepmania_timing.h"

#include "../core/checked_math.h"
#include "../core/text_util.h"
#include "../core/timing_arithmetic.h"
#include "id_source.h"
#include "stepmania_parse_state.h"
#include "stepmania_position.h"
#include "stepmania_source.h"
#include "stepmania_text.h"
#include <wormedit/core/document.h>
#include <wormedit/core/rational.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace wormedit::stepmania_detail {

using format_detail::id_source_t;

namespace {

auto position_row(signed_rational_t beat, std::uint64_t divisions, std::size_t order,
                  std::optional<std::size_t> offset) -> std::uint64_t {
    if (beat.numerator < 0)
        fail(stepmania_parse_diagnostic_code_t::invalid_timing,
             "Timing positions cannot be negative", order, offset);
    if (beat.denominator > std::numeric_limits<std::uint64_t>::max() / 4U)
        fail(stepmania_parse_diagnostic_code_t::position_not_representable,
             "Beat denominator exceeds the exact position range", order, offset);
    const auto rows = checked_math::multiply_divide_exact(static_cast<std::uint64_t>(beat.numerator), divisions,
                                            beat.denominator * 4U);
    if (rows) return *rows;
    // Decimal spellings of thirds cannot be exact. Accept only the sub-microbeat
    // formatting error around an otherwise representable editor row.
    const auto rounded = timing_arithmetic::rounded_factor_ratio(
        {static_cast<std::uint64_t>(beat.numerator), divisions, 1, 1}, {beat.denominator, 4, 1});
    if (rounded && std::abs(to_long_double(beat) - static_cast<long double>(*rounded) * 4 / divisions) <= 0.000001L)
        return *rounded;
    fail(stepmania_parse_diagnostic_code_t::position_not_representable,
         "Beat position does not land on the selected exact editor grid", order, offset);
}

auto exact_product_ratio(std::array<std::uint64_t, 3> numerator,
                         std::array<std::uint64_t, 3> denominator) -> std::optional<std::uint64_t> {
    for (auto& top : numerator)
        for (auto& bottom : denominator) {
            const auto common = std::gcd(top, bottom);
            top /= common;
            bottom /= common;
        }
    if (std::ranges::any_of(denominator, [](auto value) { return value != 1; }))
        return std::nullopt;
    std::uint64_t result{1};
    for (const auto value : numerator) {
        if (value != 0 && result > std::numeric_limits<std::uint64_t>::max() / value)
            return std::nullopt;
        result *= value;
    }
    return result;
}

struct timing_parser_t {
    const std::vector<field_t>& song_fields;
    const std::vector<field_t>& chart_fields;
    stepmania_profile_t profile;
    chart_document_t& chart;
    id_source_t& ids;
    std::size_t& event_total;
    const stepmania_parse_options_t& options;
    std::vector<stepmania_parse_diagnostic_t>& diagnostics;
    std::vector<field_t> effective;
    std::set<std::size_t> chart_source_orders;
    bool reported_negative_bpm{};
    bool reported_negative_stop{};

    timing_parser_t(const std::vector<field_t>& song, const std::vector<field_t>& chart_source,
                    stepmania_profile_t source_profile, chart_document_t& target,
                    id_source_t& id_source, std::size_t& total,
                    const stepmania_parse_options_t& parse_options,
                    std::vector<stepmania_parse_diagnostic_t>& output)
        : song_fields(song), chart_fields(chart_source), profile(source_profile), chart(target),
          ids(id_source), event_total(total), options(parse_options), diagnostics(output),
          effective(song) {
        if (profile != stepmania_profile_t::ssc) return;
        for (const auto key : {"OFFSET", "BPMS", "STOPS", "DELAYS", "WARPS", "SCROLLS", "SPEEDS"}) {
            const auto overrides = fields_for_key(chart_fields, key);
            if (overrides.empty()) continue;
            std::erase_if(effective, [&](const auto& field) { return text_util::ascii_upper(std::string(field.key)) == key; });
            for (const auto* field : overrides) effective.push_back(*field);
        }
        for (const auto& field : chart_fields) chart_source_orders.insert(field.order);
    }

    auto provenance(std::string key, std::string spelling, std::size_t order)
        -> source_provenance_t {
        const auto source_profile = profile == stepmania_profile_t::ssc &&
                                    chart_source_orders.contains(order)
                                        ? "ssc:chart"
                                        : profile == stepmania_profile_t::sm ? "sm" : "ssc";
        return {format_family_t::stepmania, source_profile, std::move(key),
                std::move(spelling), order};
    }

    void count_event(const field_t& field) {
        if (++event_total > options.max_events)
            fail(stepmania_parse_diagnostic_code_t::event_limit,
                 "StepMania file exceeds the configured event limit", field.order, field.offset);
    }

    template <typename Callback>
    void read_pairs(std::string_view key, Callback&& callback) {
        const auto* field = last_field(effective, key);
        if (!field || trim(field->value).empty()) return;
        for (const auto item : split(field->value, ',')) {
            const auto parts = split(item, '=');
            if (parts.size() != 2)
                fail(stepmania_parse_diagnostic_code_t::invalid_timing,
                     std::string(key) + " entries must have beat=value form", field->order,
                     field->offset);
            const auto beat = decimal_rational(parts[0]);
            const auto value = decimal_rational(parts[1]);
            if (!beat || !value)
                fail(stepmania_parse_diagnostic_code_t::invalid_timing,
                     std::string(key) + " entry contains an invalid decimal", field->order,
                     field->offset);
            const auto row = position_row(*beat, chart.divisions_per_standard_measure,
                                          field->order, field->offset);
            callback(*beat, *value, row, *field);
            count_event(*field);
        }
    }

    void parse_offset() {
        const auto* offset = last_field(effective, "OFFSET");
        if (!offset) return;
        const auto parsed = decimal_rational(offset->value);
        if (!parsed)
            fail(stepmania_parse_diagnostic_code_t::invalid_timing,
                 "OFFSET must be a finite decimal number", offset->order, offset->offset);
        chart.beat_zero_audio_offset_seconds = {-parsed->numerator, parsed->denominator};
    }

    struct bpm_entry_t {
        signed_rational_t beat, bpm;
        std::uint64_t row{};
        const field_t* field{};
        auto operator==(const bpm_entry_t&) const -> bool = default;
    };

    auto source_bpms() -> std::vector<bpm_entry_t> {
        std::vector<bpm_entry_t> entries;
        read_pairs("BPMS", [&](auto beat, auto bpm, auto row, const field_t& field) {
            if (bpm.numerator == 0)
                fail(stepmania_parse_diagnostic_code_t::invalid_timing, "BPM cannot be zero",
                     field.order, field.offset);
            entries.emplace_back(beat, bpm, row, &field);
        });
        std::stable_sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
            return to_long_double(left.beat) < to_long_double(right.beat);
        });
        return entries;
    }

    void parse_bpms() {
        const auto entries = source_bpms();
        for (std::size_t index = 0; index < entries.size(); ++index) {
            const auto& [beat, bpm, row, field] = entries[index];
            if (bpm.numerator > 0) {
                chart.bpms.push_back({.id=ids.take<object_id_t>(),
                    .position=local_position(row, chart.divisions_per_standard_measure),
                    .beats_per_minute=bpm, .provenance=provenance("BPMS", "", field->order)});
                continue;
            }
            validate_legacy_bpm(*field);
            auto boundary = index + 1;
            while (boundary < entries.size() && entries[boundary].bpm.numerator <= 0)
                ++boundary;
            if (boundary == entries.size() || entries[boundary].row <= row)
                fail(stepmania_parse_diagnostic_code_t::invalid_timing,
                     "Legacy negative BPM region needs a later positive BPM boundary",
                     field->order, field->offset);
            chart.warps.push_back({.id=ids.take<object_id_t>(),
                .span={local_position(row, chart.divisions_per_standard_measure),
                       local_position(entries[boundary].row, chart.divisions_per_standard_measure)},
                .source_encoding=warp_provenance_t::negative_bpm,
                .provenance=provenance("BPMS", "negative BPM region", field->order)});
            if (!reported_negative_bpm) {
                diagnostics.push_back({.severity=diagnostic_severity_t::warning,
                    .code=stepmania_parse_diagnostic_code_t::legacy_warp_encoding,
                    .message="Legacy negative BPM timing was canonicalized to beat-domain warps; additional events of this encoding are summarized here",
                    .location={field->order, field->offset}});
                reported_negative_bpm = true;
            }
            index = boundary - 1;
        }
        source_bpm_rows = entries;
    }

    auto effective_bpm(std::uint64_t row) -> std::optional<signed_rational_t> {
        std::optional<signed_rational_t> result;
        for (const auto& entry : source_bpm_rows) {
            const auto entry_row = entry.row;
            if (entry_row > row) break;
            const auto bpm = entry.bpm;
            if (bpm.numerator > 0) result = bpm;
        }
        return result;
    }

    void validate_legacy_bpm(const field_t& field) {
        if (options.source_implementation_profile != stepmania_implementation_profile_t::unspecified ||
            (options.source_timing_syntax != stepmania_timing_syntax_t::unspecified &&
             options.source_timing_syntax != stepmania_timing_syntax_t::legacy_negative_bpm))
            fail(stepmania_parse_diagnostic_code_t::implementation_profile_mismatch,
                 "Negative BPM warp syntax is outside the selected implementation or timing syntax profile",
                 field.order, field.offset);
    }

    void validate_legacy_stop(const field_t& field) {
        if (options.source_implementation_profile != stepmania_implementation_profile_t::unspecified ||
            (options.source_timing_syntax != stepmania_timing_syntax_t::unspecified &&
             options.source_timing_syntax != stepmania_timing_syntax_t::legacy_negative_stop))
            fail(stepmania_parse_diagnostic_code_t::implementation_profile_mismatch,
                 "Negative STOP warp syntax is outside the selected implementation or timing syntax profile",
                 field.order, field.offset);
    }

    void parse_stops() {
        read_pairs("STOPS", [&](auto, auto duration, auto row, const field_t& field) {
            if (duration.numerator >= 0) {
                chart.pauses.push_back({.id=ids.take<object_id_t>(),
                    .position=local_position(row, chart.divisions_per_standard_measure),
                    .kind=pause_kind_t::stop, .duration=duration, .source_unit=pause_unit_t::seconds,
                    .provenance=provenance("STOPS", "", field.order)});
                return;
            }
            validate_legacy_stop(field);
            const auto bpm = effective_bpm(row);
            if (!bpm || bpm->numerator <= 0)
                fail(stepmania_parse_diagnostic_code_t::invalid_timing,
                     "Legacy negative STOP warp needs a positive effective BPM", field.order,
                     field.offset);
            const auto span = exact_product_ratio({static_cast<std::uint64_t>(-duration.numerator),
                static_cast<std::uint64_t>(bpm->numerator), chart.divisions_per_standard_measure},
                {duration.denominator, bpm->denominator, 240});
            if (!span || *span == 0 || row > std::numeric_limits<std::uint64_t>::max() - *span)
                fail(stepmania_parse_diagnostic_code_t::position_not_representable,
                     "Legacy negative STOP warp length is not exactly representable",
                     field.order, field.offset);
            chart.warps.push_back({.id=ids.take<object_id_t>(),
                .span={local_position(row, chart.divisions_per_standard_measure),
                       local_position(row + *span, chart.divisions_per_standard_measure)},
                .source_encoding=warp_provenance_t::negative_stop,
                .provenance=provenance("STOPS", "negative STOP", field.order)});
            if (!reported_negative_stop) {
                diagnostics.push_back({.severity=diagnostic_severity_t::warning,
                    .code=stepmania_parse_diagnostic_code_t::legacy_warp_encoding,
                    .message="Legacy negative STOP timing was canonicalized to beat-domain warps; additional events of this encoding are summarized here",
                    .location={field.order, field.offset}});
                reported_negative_stop = true;
            }
        });
    }

    void parse_delays() {
        read_pairs("DELAYS", [&](auto, auto duration, auto row, const field_t& field) {
            if (duration.numerator < 0)
                fail(stepmania_parse_diagnostic_code_t::invalid_timing,
                     "DELAYS durations cannot be negative", field.order, field.offset);
            chart.pauses.push_back({.id=ids.take<object_id_t>(),
                .position=local_position(row, chart.divisions_per_standard_measure),
                .kind=pause_kind_t::delay, .duration=duration, .source_unit=pause_unit_t::seconds,
                .provenance=provenance("DELAYS", "", field.order)});
        });
    }

    void parse_warps() {
        read_pairs("WARPS", [&](auto, auto length, auto row, const field_t& field) {
            if (options.source_timing_syntax != stepmania_timing_syntax_t::unspecified &&
                options.source_timing_syntax != stepmania_timing_syntax_t::native_warps)
                fail(stepmania_parse_diagnostic_code_t::implementation_profile_mismatch,
                     "WARPS syntax requires the native_warps source profile", field.order,
                     field.offset);
            if (length.numerator <= 0)
                fail(stepmania_parse_diagnostic_code_t::invalid_timing,
                     "WARPS lengths must be positive", field.order, field.offset);
            const auto span = position_row(length, chart.divisions_per_standard_measure,
                                           field.order, field.offset);
            if (row > std::numeric_limits<std::uint64_t>::max() - span)
                fail(stepmania_parse_diagnostic_code_t::position_not_representable,
                     "Warp endpoint overflows the editor position range", field.order,
                     field.offset);
            chart.warps.push_back({.id=ids.take<object_id_t>(),
                .span={local_position(row, chart.divisions_per_standard_measure),
                       local_position(row + span, chart.divisions_per_standard_measure)},
                .source_encoding=warp_provenance_t::native,
                .provenance=provenance("WARPS", "", field.order)});
        });
    }

    void parse_scrolls() {
        read_pairs("SCROLLS", [&](auto, auto multiplier, auto row, const field_t& field) {
            chart.scrolls.push_back({.id=ids.take<object_id_t>(),
                .position=local_position(row, chart.divisions_per_standard_measure),
                .multiplier=multiplier, .provenance=provenance("SCROLLS", "", field.order)});
        });
    }

    void parse_speeds() {
        const auto* field = last_field(effective, "SPEEDS");
        if (!field || trim(field->value).empty()) return;
        for (const auto item : split(field->value, ',')) {
            const auto parts = split(item, '=');
            if (parts.size() != 4)
                fail(stepmania_parse_diagnostic_code_t::invalid_timing,
                     "SPEEDS entries require beat=ratio=duration=unit", field->order, field->offset);
            const auto beat = decimal_rational(parts[0]);
            const auto ratio = decimal_rational(parts[1]);
            const auto duration = decimal_rational(parts[2]);
            std::uint64_t unit{};
            if (!beat || !ratio || !duration || duration->numerator < 0 ||
                !parse_unsigned(parts[3], unit) || unit > 1)
                fail(stepmania_parse_diagnostic_code_t::invalid_timing,
                     "SPEEDS contains an invalid beat, multiplier, duration, or unit",
                     field->order, field->offset);
            const auto row = position_row(*beat, chart.divisions_per_standard_measure,
                                          field->order, field->offset);
            chart.speeds.push_back({.id=ids.take<object_id_t>(),
                .position=local_position(row, chart.divisions_per_standard_measure),
                .multiplier=*ratio,
                .transition_beats={static_cast<std::uint64_t>(duration->numerator), duration->denominator},
                .transition_is_seconds=unit == 1,
                .provenance=provenance("SPEEDS", "", field->order)});
            count_event(*field);
        }
    }

    void parse_all() {
        parse_offset();
        parse_bpms();
        parse_stops();
        parse_delays();
        parse_warps();
        parse_scrolls();
        parse_speeds();
    }

    std::vector<bpm_entry_t> source_bpm_rows;
};

} // namespace

void parse_timing_fields(stepmania_parse_state_t& context, const std::vector<field_t>& song_fields,
                         const std::vector<field_t>& chart_fields, chart_document_t& chart) {
    timing_parser_t{song_fields, chart_fields,         context.profile, chart,
                    context.ids, context.total_events, context.options, context.diagnostics}
        .parse_all();
}

} // namespace wormedit::stepmania_detail
