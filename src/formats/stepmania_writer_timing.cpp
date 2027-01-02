#include "stepmania_writer_timing.h"

#include "../core/timing_arithmetic.h"
#include "stepmania_position.h"
#include "stepmania_text.h"
#include <wormedit/core/document.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace wormedit::stepmania_detail {

namespace {

auto scaled_ratio(std::array<std::uint64_t, 3> numerator, std::array<std::uint64_t, 3> denominator)
    -> std::optional<signed_rational_t> {
    for (auto& top : numerator)
        for (auto& bottom : denominator) {
            const auto common = std::gcd(top, bottom);
            top /= common;
            bottom /= common;
        }
    std::uint64_t top{1};
    std::uint64_t bottom{1};
    for (const auto factor : numerator) {
        if (factor != 0 && top > std::numeric_limits<std::uint64_t>::max() / factor)
            return std::nullopt;
        top *= factor;
    }
    for (const auto factor : denominator) {
        if (factor != 0 && bottom > std::numeric_limits<std::uint64_t>::max() / factor)
            return std::nullopt;
        bottom *= factor;
    }
    if (bottom == 0 || top > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return std::nullopt;
    return signed_rational_t{static_cast<std::int64_t>(top), bottom};
}

auto beat_at_row(std::uint64_t row, std::uint64_t divisions) -> std::optional<signed_rational_t> {
    return timing_arithmetic::rows_to_beat_fraction(row, divisions);
}

struct timing_fields_builder_t {
    struct event_t {
        std::uint64_t row{};
        std::size_t source_order{};
        std::string text;
        auto operator<=>(const event_t&) const = default;
        auto operator==(const event_t&) const -> bool = default;
    };
    const chart_document_t& chart;
    const stepmania_write_options_t& options;
    std::vector<stepmania_write_diagnostic_t>& diagnostics;
    warp_encoding_t encoding;
    bool reported_legacy_conversion{};
    std::set<std::string> approximated_fields;
    std::vector<event_t> bpm_events, stop_events, delay_events;
    struct warp_range_t {
        std::uint64_t begin{}, end{};
        auto operator<=>(const warp_range_t&) const = default;
        auto operator==(const warp_range_t&) const -> bool = default;
    };
    std::vector<warp_range_t> warps;
    std::vector<stepmania_timing_field_t> result;

    timing_fields_builder_t(const chart_document_t& source_chart,
                            const stepmania_write_options_t& write_options,
                            std::vector<stepmania_write_diagnostic_t>& output_diagnostics)
        : chart(source_chart), options(write_options), diagnostics(output_diagnostics),
          encoding(select_warp_encoding(write_options)) {}

    static auto select_warp_encoding(const stepmania_write_options_t& options) -> warp_encoding_t {
        if (options.target_implementation_profile !=
            stepmania_implementation_profile_t::unspecified) return warp_encoding_t::native;
        switch (options.target_timing_syntax) {
        case stepmania_timing_syntax_t::native_warps: return warp_encoding_t::native;
        case stepmania_timing_syntax_t::legacy_negative_bpm: return warp_encoding_t::negative_bpm;
        case stepmania_timing_syntax_t::legacy_negative_stop: return warp_encoding_t::negative_stop;
        case stepmania_timing_syntax_t::unspecified: return options.warp_encoding;
        }
        return options.warp_encoding;
    }

    void report(stepmania_write_diagnostic_code_t code, std::string message, std::string field,
                diagnostic_severity_t severity = diagnostic_severity_t::error) {
        if (code == stepmania_write_diagnostic_code_t::legacy_warp_conversion) {
            if (reported_legacy_conversion) return;
            reported_legacy_conversion = true;
        }
        diagnostics.push_back({severity, code, std::move(message), std::move(field)});
    }
    auto value_text(signed_rational_t value, std::string_view field)
        -> std::optional<std::string> {
        auto text = rational_decimal(value);
        if (!text && options.allow_timing_approximation) {
            text = rational_decimal(value, true);
            if (text && approximated_fields.emplace(field).second)
                report(stepmania_write_diagnostic_code_t::unrepresentable_position,
                    "Timing values were rounded to six decimal places for StepMania export",
                    std::string(field), diagnostic_severity_t::warning);
        }
        if (!text) report(stepmania_write_diagnostic_code_t::unrepresentable_position,
            "Timing value cannot be written as an exact StepMania decimal", std::string(field));
        return text;
    }
    auto beat_text(std::uint64_t row, std::string_view field) -> std::optional<std::string> {
        const auto beat = beat_at_row(row, chart.divisions_per_standard_measure);
        return beat ? value_text(*beat, field) : std::nullopt;
    }
    auto position_for(local_position_t position, std::string_view field)
        -> std::optional<std::uint64_t> {
        const auto row = absolute_row_for(chart, position);
        if (!row) report(stepmania_write_diagnostic_code_t::invalid_document,
            "Timing event position does not reference a chart measure", std::string(field));
        return row;
    }
    void check_profile_support() {
        if (options.profile != stepmania_profile_t::sm) return;
        if (!chart.scrolls.empty()) report(stepmania_write_diagnostic_code_t::unsupported_feature,
            "This SM writer profile cannot represent SCROLLS", "SCROLLS");
        if (!chart.speeds.empty()) report(stepmania_write_diagnostic_code_t::unsupported_feature,
            "This SM writer profile cannot represent SPEEDS", "SPEEDS");
        if (!chart.warps.empty() && encoding == warp_encoding_t::native)
            report(stepmania_write_diagnostic_code_t::unsupported_feature,
                "This SM writer profile requires an explicit legacy strategy for warps", "WARPS");
    }
    void collect_bpms() {
        // StepMania reads these as warps, so writing them would change the chart.
        if (std::ranges::any_of(chart.bpms, [](const auto& event) { return event.beats_per_minute.numerator < 0; }))
            report(stepmania_write_diagnostic_code_t::unsupported_feature,
                "StepMania cannot represent a negative BPM", "BPMS");
        for (const auto& event : chart.bpms) {
            const auto row = position_for(event.position, "BPMS");
            const auto beat = row ? beat_text(*row, "BPMS") : std::nullopt;
            const auto bpm = value_text(event.beats_per_minute, "BPMS");
            if (row && beat && bpm) bpm_events.emplace_back(*row, event.provenance.source_order,
                                                             *beat + "=" + *bpm);
        }
        std::stable_sort(bpm_events.begin(), bpm_events.end());
    }
    void collect_warps() {
        for (const auto& event : chart.warps) {
            const auto begin = position_for(event.span.begin, "WARPS");
            const auto end = position_for(event.span.end, "WARPS");
            if (!begin || !end || *end <= *begin) {
                report(stepmania_write_diagnostic_code_t::invalid_document,
                    "Warp must have a positive span within the chart measure table", "WARPS");
                continue;
            }
            warps.emplace_back(*begin, *end);
        }
        std::ranges::sort(warps);
        if (encoding == warp_encoding_t::reject && !warps.empty())
            report(stepmania_write_diagnostic_code_t::unsupported_feature,
                   "Selected warp policy rejects StepMania warps", "WARPS");
    }
    auto warp_ranges() const -> const std::vector<warp_range_t>& {
        return warps;
    }
    void validate_legacy_warp_conflicts() {
        if (encoding != warp_encoding_t::negative_bpm &&
            encoding != warp_encoding_t::negative_stop) return;
        const auto ranges = warp_ranges();
        for (std::size_t index = 1; index < ranges.size(); ++index)
            if (ranges[index].begin <= ranges[index - 1].end)
                report(stepmania_write_diagnostic_code_t::unsupported_feature,
                    "Overlapping or adjacent warps cannot be encoded exactly by the selected legacy strategy",
                    "WARPS");
        validate_no_timing_inside_warps(ranges);
    }
    void validate_no_timing_inside_warps(const std::vector<warp_range_t>& ranges) {
        for (const auto& bpm : chart.bpms) {
            const auto row = position_for(bpm.position, "BPMS");
            if (row && std::ranges::any_of(ranges, [&](const auto& warp) {
                    return *row > warp.begin && *row < warp.end;
                })) report(stepmania_write_diagnostic_code_t::unsupported_feature,
                    "A BPM change inside a warp prevents exact legacy encoding", "BPMS");
        }
        for (const auto& pause : chart.pauses) {
            const auto field = pause.kind == pause_kind_t::stop ? "STOPS" : "DELAYS";
            const auto row = position_for(pause.position, field);
            if (row && std::ranges::any_of(ranges, [&](const auto& warp) {
                    return *row >= warp.begin && *row < warp.end;
                })) report(stepmania_write_diagnostic_code_t::unsupported_feature,
                    "A pause inside a warp cannot be encoded by this legacy warp strategy", field);
        }
    }
    auto bpm_at_row(std::uint64_t row, const std::vector<event_t>& source)
        -> std::optional<std::string> {
        std::optional<std::string> value;
        for (const auto& event : source) {
            if (event.row > row) break;
            const auto equals = event.text.find('=');
            if (equals != std::string::npos) value = event.text.substr(equals + 1);
        }
        return value;
    }
    void encode_negative_bpm_warps() {
        if (encoding != warp_encoding_t::negative_bpm || warps.empty()) return;
        const auto original = bpm_events;
        for (const auto& warp : warps) {
            const auto [begin, end] = warp;
            append_negative_bpm_warp(begin, end, original);
        }
        std::stable_sort(bpm_events.begin(), bpm_events.end());
    }
    void append_negative_bpm_warp(std::uint64_t begin, std::uint64_t end,
                                  const std::vector<event_t>& original) {
        const auto bpm = bpm_at_row(begin, original);
        const auto start_text = beat_text(begin, "BPMS");
        const auto end_text = beat_text(end, "BPMS");
        if (!bpm || !start_text || !end_text) {
            report(stepmania_write_diagnostic_code_t::unsupported_feature,
                "Legacy negative BPM encoding requires a positive BPM at the warp start", "BPMS");
            return;
        }
        const auto parsed_bpm = decimal_rational(*bpm);
        const auto negative = parsed_bpm
            ? rational_decimal({-parsed_bpm->numerator, parsed_bpm->denominator}) : std::nullopt;
        if (!negative) {
            report(stepmania_write_diagnostic_code_t::unrepresentable_position,
                   "Warp start BPM cannot be negated exactly", "BPMS");
            return;
        }
        std::erase_if(bpm_events, [&](const auto& event) {
            return event.row >= begin && event.row < end;
        });
        bpm_events.emplace_back(begin, 0, *start_text + "=" + *negative);
        if (std::ranges::none_of(bpm_events, [&](const auto& event) {
                return event.row == end;
            })) bpm_events.emplace_back(end, 1, *end_text + "=" + *bpm);
        report(stepmania_write_diagnostic_code_t::legacy_warp_conversion,
               "Warp emitted through legacy negative BPM encoding", "WARPS",
               diagnostic_severity_t::warning);
    }
    auto negative_stop_duration(std::uint64_t begin, std::uint64_t end)
        -> std::optional<std::string> {
        std::optional<std::string> bpm_text;
        std::uint64_t bpm_row{};
        for (const auto& event : chart.bpms) {
            const auto row = absolute_row_for(chart, event.position);
            if (!row || *row > begin) continue;
            if (!bpm_text || *row >= bpm_row) {
                bpm_row = *row;
                bpm_text = value_text(event.beats_per_minute, "BPMS");
            }
        }
        if (!bpm_text) return std::nullopt;
        const auto bpm = decimal_rational(*bpm_text);
        if (!bpm || bpm->numerator <= 0) return std::nullopt;
        auto seconds = scaled_ratio({end - begin, 240, bpm->denominator},
            {chart.divisions_per_standard_measure, static_cast<std::uint64_t>(bpm->numerator), 1});
        if (!seconds) return std::nullopt;
        seconds->numerator = -seconds->numerator;
        return rational_decimal(*seconds);
    }
    void encode_negative_stop_warps() {
        if (encoding != warp_encoding_t::negative_stop) return;
        for (const auto& warp : warps) {
            const auto [begin, end] = warp;
            const auto start = beat_text(begin, "STOPS");
            const auto duration = negative_stop_duration(begin, end);
            if (!start || !duration) {
                report(stepmania_write_diagnostic_code_t::unsupported_feature,
                    "Warp cannot be converted to an exact negative STOP duration", "STOPS");
                continue;
            }
            stop_events.emplace_back(begin, 0, *start + "=" + *duration);
            report(stepmania_write_diagnostic_code_t::legacy_warp_conversion,
                "Warp emitted through legacy negative STOP encoding", "WARPS",
                diagnostic_severity_t::warning);
        }
    }
    void collect_pauses() {
        for (const auto& event : chart.pauses) {
            if (event.source_unit != pause_unit_t::seconds) {
                report(stepmania_write_diagnostic_code_t::unsupported_feature,
                    "StepMania export requires pause durations in seconds", "STOPS/DELAYS");
                continue;
            }
            const auto field = event.kind == pause_kind_t::stop ? "STOPS" : "DELAYS";
            const auto row = position_for(event.position, field);
            const auto beat = row ? beat_text(*row, field) : std::nullopt;
            const auto duration = value_text(event.duration, field);
            if (row && beat && duration)
                (event.kind == pause_kind_t::stop ? stop_events : delay_events)
                    .emplace_back(*row, event.provenance.source_order, *beat + "=" + *duration);
        }
    }
    void serialize_events(std::vector<event_t>& events, std::string key) {
        if (events.empty()) return;
        std::stable_sort(events.begin(), events.end());
        std::string value;
        for (const auto& event : events) {
            if (!value.empty()) value.push_back(',');
            value += event.text;
        }
        result.emplace_back(std::move(key), std::move(value));
    }
    void append_offset() {
        if (chart.beat_zero_audio_offset_seconds.numerator ==
            std::numeric_limits<std::int64_t>::min()) {
            report(stepmania_write_diagnostic_code_t::unrepresentable_position,
                   "Beat-zero offset cannot be negated in the supported rational range", "OFFSET");
            return;
        }
        const auto offset = value_text({-chart.beat_zero_audio_offset_seconds.numerator,
                                        chart.beat_zero_audio_offset_seconds.denominator}, "OFFSET");
        if (offset) result.emplace_back("OFFSET", *offset);
    }
    void append_native_warps() {
        if (encoding != warp_encoding_t::native || warps.empty()) return;
        std::vector<event_t> events;
        for (const auto& warp : warps) {
            const auto [begin, end] = warp;
            const auto start = beat_text(begin, "WARPS");
            const auto length = beat_at_row(end - begin, chart.divisions_per_standard_measure);
            const auto duration = length ? value_text(*length, "WARPS") : std::nullopt;
            if (start && duration) events.emplace_back(begin, 0, *start + "=" + *duration);
        }
        serialize_events(events, "WARPS");
    }
    void collect_scrolls() {
        std::vector<event_t> events;
        for (const auto& event : chart.scrolls) {
            const auto row = position_for(event.position, "SCROLLS");
            const auto beat = row ? beat_text(*row, "SCROLLS") : std::nullopt;
            const auto value = value_text(event.multiplier, "SCROLLS");
            if (row && beat && value)
                events.emplace_back(*row, event.provenance.source_order, *beat + "=" + *value);
        }
        serialize_events(events, "SCROLLS");
    }
    void collect_speeds() {
        std::vector<event_t> events;
        for (const auto& event : chart.speeds) {
            const auto row = position_for(event.position, "SPEEDS");
            const auto beat = row ? beat_text(*row, "SPEEDS") : std::nullopt;
            const auto multiplier = value_text(event.multiplier, "SPEEDS");
            if (event.transition_beats.numerator >
                static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                report(stepmania_write_diagnostic_code_t::unrepresentable_position,
                    "SPEEDS duration exceeds the supported signed rational range", "SPEEDS");
                continue;
            }
            const auto duration = value_text({
                static_cast<std::int64_t>(event.transition_beats.numerator),
                event.transition_beats.denominator}, "SPEEDS");
            if (!duration) report(stepmania_write_diagnostic_code_t::unrepresentable_position,
                "SPEEDS duration cannot be written as an exact decimal", "SPEEDS");
            if (row && beat && multiplier && duration)
                events.emplace_back(*row, event.provenance.source_order,
                    *beat + "=" + *multiplier + "=" + *duration + "=" +
                    (event.transition_is_seconds ? "1" : "0"));
        }
        serialize_events(events, "SPEEDS");
    }
    auto build() -> std::vector<stepmania_timing_field_t> {
        check_profile_support();
        collect_bpms();
        collect_warps();
        validate_legacy_warp_conflicts();
        encode_negative_bpm_warps();
        collect_pauses();
        encode_negative_stop_warps();
        append_offset();
        serialize_events(bpm_events, "BPMS");
        serialize_events(stop_events, "STOPS");
        serialize_events(delay_events, "DELAYS");
        append_native_warps();
        collect_scrolls();
        collect_speeds();
        return std::move(result);
    }
};

} // namespace

auto make_timing_fields(const chart_document_t& chart, const stepmania_write_options_t& options,
                        std::vector<stepmania_write_diagnostic_t>& diagnostics)
    -> std::vector<stepmania_timing_field_t> {
    return timing_fields_builder_t{chart, options, diagnostics}.build();
}

} // namespace wormedit::stepmania_detail
