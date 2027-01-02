#include "../core/text_util.h"
#include "format_failure.h"
#include "id_source.h"
#include "stepmania_keysounds.h"
#include "stepmania_note_rows.h"
#include "stepmania_notes.h"
#include "stepmania_parse_state.h"
#include "stepmania_resources.h"
#include "stepmania_source.h"
#include "stepmania_text.h"
#include "stepmania_timing.h"
#include <wormedit/core/lane_profiles.h>
#include <wormedit/core/measure.h>
#include <wormedit/formats/stepmania.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <new>
#include <string_view>
#include <utility>

namespace wormedit::stepmania_detail {

namespace {

using format_detail::id_source_t;

constexpr std::size_t sm_source_order_stride = 6;

auto valid_utf8(std::string_view text) -> std::optional<std::size_t> {
    return text_util::invalid_utf8_offset(text);
}

struct stepmania_note_fields_t {
    std::string step_type, description, difficulty, meter, radar;
    auto operator==(const stepmania_note_fields_t&) const -> bool = default;
};

auto parse_note_source(const chart_source_t& source, stepmania_profile_t profile,
                       std::size_t chart_order)
    -> stepmania_note_fields_t {
    const auto* notes = last_field(source.fields, "NOTES");
    if (!notes)
        fail(stepmania_parse_diagnostic_code_t::invalid_notes, "Chart has no #NOTES map",
             chart_order);
    if (profile == stepmania_profile_t::ssc) {
        auto step_type = last_field(source.fields, "STEPSTYPE");
        if (!step_type)
            fail(stepmania_parse_diagnostic_code_t::invalid_notes,
                 "SSC chart is missing #STEPSTYPE", notes->order, notes->offset);
        const auto description = last_field(source.fields, "DESCRIPTION");
        const auto difficulty = last_field(source.fields, "DIFFICULTY");
        const auto meter = last_field(source.fields, "METER");
        const auto radar = last_field(source.fields, "RADARVALUES");
        return {canonical_step_type(trim(step_type->value)),
                description ? std::string(trim(description->value)) : "",
                difficulty ? std::string(trim(difficulty->value)) : "Edit",
                meter ? std::string(trim(meter->value)) : "1",
                radar ? std::string(trim(radar->value)) : "0,0,0,0,0"};
    }
    const auto parts = split(notes->value, ':');
    if (parts.size() < 6)
        fail(stepmania_parse_diagnostic_code_t::invalid_notes,
             "SM #NOTES must contain six colon-separated fields", notes->order, notes->offset);
    return {canonical_step_type(trim(parts[0])), std::string(trim(parts[1])), std::string(trim(parts[2])),
            std::string(trim(parts[3])), std::string(trim(parts[4]))};
}

auto make_layout(std::string step_type, std::uint32_t count, id_source_t& ids) -> lane_layout_t {
    auto layout=make_stepmania_layout(step_type,count);
    for (auto& lane:layout.lanes) lane.id=ids.take<lane_id_t>();
    return layout;
}

auto as_metadata_group(const std::vector<field_t>& fields, stepmania_profile_t profile,
                       const std::shared_ptr<const std::vector<std::byte>>& bytes)
    -> format_metadata_t {
    format_metadata_t group;
    group.family = format_family_t::stepmania;
    group.encoding.detected = text_encoding_t::utf8;
    group.encoding.original_bytes = bytes;
    group.encoding.unchanged_since_import = true;
    group.ordered_fields.reserve(fields.size());
    group.ordered_field_source_orders.reserve(fields.size());
    for (const auto& field : fields) {
        group.ordered_fields.emplace_back(field.key, field.value);
        group.ordered_field_source_orders.push_back(
            profile == stepmania_profile_t::sm
                ? field.order * sm_source_order_stride : field.order);
    }
    return group;
}

auto make_note_measures(std::size_t count) -> std::vector<measure_chunk_t> {
    std::vector<measure_chunk_t> measures;
    measures.reserve(count);
    for (std::size_t measure = 0; measure < count; ++measure)
        measures.push_back({.id=measure_id_t{measure + 1},
                            .definition={{1, 1}, meter_t{4, 4}}});
    if (measures.empty())
        measures.push_back({.id=measure_id_t{1}, .definition={{1, 1}, meter_t{4, 4}}});
    return measures;
}

auto maximum_timing_measure(const chart_document_t& chart, std::size_t note_measure_count)
    -> std::uint64_t {
    auto maximum = static_cast<std::uint64_t>(note_measure_count);
    const auto extend = [&](local_position_t position) {
        maximum = std::max(maximum, position.measure.value);
    };
    for (const auto& event : chart.bpms) extend(event.position);
    for (const auto& event : chart.pauses) extend(event.position);
    for (const auto& event : chart.scrolls) extend(event.position);
    for (const auto& event : chart.speeds) extend(event.position);
    for (const auto& event : chart.warps) {
        extend(event.span.begin);
        extend(event.span.end);
    }
    return maximum;
}

void extend_note_measures(std::vector<measure_chunk_t>& measures, std::uint64_t maximum,
                          std::size_t max_measures, std::size_t chart_order,
                          const field_t& note_field) {
    if (maximum > max_measures)
        fail(stepmania_parse_diagnostic_code_t::measure_limit,
             "StepMania timing exceeds the configured measure limit", chart_order,
             note_field.offset);
    while (measures.size() < maximum)
        measures.push_back({.id=measure_id_t{measures.size() + 1},
                            .definition={{1, 1}, meter_t{4, 4}}});
}

auto parse_one_chart(stepmania_parse_state_t& context, const chart_source_t& source,
                     const std::vector<field_t>& song_fields, std::size_t chart_index)
    -> chart_document_t {
    const auto [step_type, description, difficulty, meter_text, radar] =
        parse_note_source(source, context.profile, chart_index);
    const auto lane_count = note_column_count(step_type);
    const auto* note_field = last_field(source.fields, "NOTES");
    if (!lane_count)
        fail(stepmania_parse_diagnostic_code_t::unsupported_step_type,
             "Unsupported StepMania step type: " + step_type, chart_index,
             note_field ? std::optional{note_field->offset} : std::nullopt);

    chart_document_t chart;
    chart.id = chart_id_t{chart_index + 1};
    chart.source_family = format_family_t::stepmania;
    chart.divisions_per_standard_measure = default_divisions_per_standard_measure;
    if (chart.divisions_per_standard_measure > context.options.max_divisions_per_standard_measure)
        fail(stepmania_parse_diagnostic_code_t::division_limit,
             "Default StepMania editor grid exceeds the configured division limit", chart_index,
             note_field->offset);
    const auto* chart_name = last_field(source.fields, "CHARTNAME");
    chart.metadata.name = chart_name ? std::string(trim(chart_name->value)) : description;
    const auto* credit = last_field(
        context.profile == stepmania_profile_t::ssc ? source.fields : song_fields, "CREDIT");
    if (credit) chart.metadata.author = std::string(trim(credit->value));
    chart.metadata.format_groups.push_back(
        as_metadata_group(source.fields, context.profile, context.source_bytes));
    if (context.profile == stepmania_profile_t::sm) {
        const auto order = (note_field ? note_field->order : chart_index) *
                           sm_source_order_stride;
        auto& group = chart.metadata.format_groups.back();
        group.ordered_fields.emplace_back("STEPSTYPE", step_type);
        group.ordered_fields.emplace_back("DESCRIPTION", description);
        group.ordered_fields.emplace_back("DIFFICULTY", difficulty);
        group.ordered_fields.emplace_back("METER", meter_text);
        group.ordered_fields.emplace_back("RADARVALUES", radar);
        for (std::size_t subfield = 1; subfield <= 5; ++subfield)
            group.ordered_field_source_orders.push_back(order + subfield);
    }
    if (const auto rating = decimal_rational(meter_text); rating && rating->numerator >= 0)
        chart.metadata.rating = *rating;
    parse_timing_fields(context, song_fields, source.fields, chart);

    std::string_view note_map = note_field->value;
    if (context.profile == stepmania_profile_t::sm) {
        const auto colon = note_field->value.rfind(':');
        if (colon == std::string::npos)
            fail(stepmania_parse_diagnostic_code_t::invalid_notes,
                 "SM #NOTES is missing its note map", note_field->order, note_field->offset);
        note_map = std::string_view(note_field->value).substr(colon + 1);
    }
    const auto rows =
        parse_row_map(note_map, *lane_count, chart.divisions_per_standard_measure,
                      context.options.max_measures, context.options.max_events, note_field->order);
    auto layout = make_layout(step_type, *lane_count, context.ids);
    if (const auto input = make_default_input_profile_for(layout)) chart.input_profile = *input;
    chart.lane_layouts.push_back({.id = context.ids.take<object_id_t>(),
                                  .position = {measure_id_t{1}, 0},
                                  .layout = layout});
    auto measures = make_note_measures(rows.size());
    chart.measures = measures;
    register_referenced_keysounds(context.keysounds, rows);
    append_note_map_rows(context, chart, rows, *lane_count, layout, *note_field);
    measures = std::move(chart.measures);
    const auto max_measure = maximum_timing_measure(chart, measures.size());
    extend_note_measures(measures, max_measure, context.options.max_measures, chart_index,
                         *note_field);
    chart.measures = std::move(measures);
    return chart;
}

void validate_stepmania_source_options(const stepmania_parse_options_t& options,
                                      std::size_t field_count) {
    if (options.source_implementation_profile ==
        stepmania_implementation_profile_t::unspecified) return;
    if (options.profile != stepmania_profile_t::ssc)
        fail(stepmania_parse_diagnostic_code_t::implementation_profile_mismatch,
             "Named StepMania implementation profiles currently cover SSC input only",
             field_count);
    if (options.source_timing_syntax != stepmania_timing_syntax_t::unspecified &&
        options.source_timing_syntax != stepmania_timing_syntax_t::native_warps)
        fail(stepmania_parse_diagnostic_code_t::implementation_profile_mismatch,
             "The selected implementation profile is audited only for native WARPS",
             field_count);
}

void append_chart_source(std::vector<chart_source_t>& charts, const field_t& field,
                         std::size_t max_charts, std::string_view limit_message) {
    if (charts.size() >= max_charts)
        fail(stepmania_parse_diagnostic_code_t::chart_limit, std::string(limit_message),
             field.order, field.offset);
    charts.push_back({{field}});
}

auto partition_sm_fields(const std::vector<field_t>& fields, std::size_t max_charts)
    -> std::pair<std::vector<field_t>, std::vector<chart_source_t>> {
    std::vector<field_t> song_fields;
    std::vector<chart_source_t> charts;
    for (const auto& field : fields) {
        if (text_util::ascii_upper(std::string(field.key)) == "NOTES")
            append_chart_source(charts, field, max_charts,
                                "StepMania file exceeds the configured chart limit");
        else
            song_fields.push_back(field);
    }
    return {std::move(song_fields), std::move(charts)};
}

auto partition_ssc_fields(const std::vector<field_t>& fields, std::size_t max_charts)
    -> std::pair<std::vector<field_t>, std::vector<chart_source_t>> {
    std::vector<field_t> song_fields;
    std::vector<chart_source_t> charts;
    chart_source_t* active{};
    for (const auto& field : fields) {
        const auto key = text_util::ascii_upper(std::string(field.key));
        if (key == "NOTEDATA") {
            if (charts.size() >= max_charts)
                fail(stepmania_parse_diagnostic_code_t::chart_limit,
                     "SSC file exceeds the configured chart limit", field.order, field.offset);
            charts.emplace_back();
            active = &charts.back();
            active->fields.push_back(field);
        } else if (active) {
            active->fields.push_back(field);
        } else if (key == "NOTES") {
            append_chart_source(charts, field, max_charts,
                                "SSC file exceeds the configured chart limit");
        } else {
            song_fields.push_back(field);
        }
    }
    return {std::move(song_fields), std::move(charts)};
}

auto partition_stepmania_fields(const std::vector<field_t>& fields,
                                const stepmania_parse_options_t& options)
    -> std::pair<std::vector<field_t>, std::vector<chart_source_t>> {
    if (options.profile == stepmania_profile_t::sm)
        return partition_sm_fields(fields, options.max_charts);
    return partition_ssc_fields(fields, options.max_charts);
}

void validate_ssc_version(const std::vector<field_t>& song_fields,
                           stepmania_profile_t profile) {
    if (profile != stepmania_profile_t::ssc) return;
    const auto versions = fields_for_key(song_fields, "VERSION");
    if (versions.size() > 1)
        fail(stepmania_parse_diagnostic_code_t::duplicate_field,
             "SSC source contains more than one song-level VERSION field",
             versions[1]->order, versions[1]->offset);
    if (versions.empty()) return;
    const auto version = decimal_rational(versions.front()->value);
    if (!version || *version != signed_rational_t{83, 100})
        fail(stepmania_parse_diagnostic_code_t::unsupported_version,
             "Only the audited StepMania 5.1 and Etterna 0.75.1 SSC version 0.83 profiles are supported",
             versions.front()->order, versions.front()->offset);
}

auto make_stepmania_song(const std::vector<field_t>& song_fields, stepmania_profile_t profile,
                         const std::shared_ptr<const std::vector<std::byte>>& bytes)
    -> song_document_t {
    song_document_t song;
    song.id = song_id_t{1};
    song.metadata.format_groups.push_back(as_metadata_group(song_fields, profile, bytes));
    if (const auto* title = last_field(song_fields, "TITLE"))
        song.metadata.title = std::string(trim(title->value));
    if (const auto* artist = last_field(song_fields, "ARTIST"))
        song.metadata.artist = std::string(trim(artist->value));
    if (const auto* start = last_field(song_fields, stepmania_sample_start_field)) {
        const auto* length = last_field(song_fields, stepmania_sample_length_field);
        song.metadata.preview = song_preview_t::from_stepmania_sample(
            start->value, length ? std::optional<std::string_view>{length->value} : std::nullopt);
    }
    return song;
}

void append_duplicate_song_field_warnings(const std::vector<field_t>& song_fields,
                                          std::vector<stepmania_parse_diagnostic_t>& diagnostics) {
    for (const auto key : {"TITLE", "ARTIST"}) {
        const auto found = fields_for_key(song_fields, key);
        for (std::size_t index = 0; index + 1 < found.size(); ++index)
            diagnostics.push_back({diagnostic_severity_t::warning,
                stepmania_parse_diagnostic_code_t::duplicate_field,
                std::string("Duplicate ") + key +
                    " retained in source metadata; last value wins",
                {found[index]->order, found[index]->offset}});
    }
}

// Songs often carry a chart the editor has no lanes for beside the playable ones,
// such as lights-cabinet lighting data. A song with only such charts is refused later.
void leave_out_unsupported_charts(std::vector<chart_source_t>& charts, stepmania_profile_t profile,
                                  std::vector<stepmania_parse_diagnostic_t>& diagnostics) {
    std::map<std::string, std::size_t> left_out;
    std::vector<chart_source_t> supported;
    for (std::size_t index = 0; index < charts.size(); ++index) {
        const auto step_type = parse_note_source(charts[index], profile, index).step_type;
        if (note_column_count(step_type)) supported.push_back(charts[index]);
        else ++left_out[step_type];
    }
    if (supported.empty()) return;
    charts = std::move(supported);
    for (const auto& [step_type, count] : left_out)
        diagnostics.push_back({diagnostic_severity_t::warning,
            stepmania_parse_diagnostic_code_t::unsupported_step_type,
            "Left out " + std::to_string(count) + " " + step_type +
                (count == 1 ? " chart" : " charts") + ": Wormedit has no lanes for this type.",
            {}});
}

auto parse_stepmania_document(std::span<const std::byte> bytes, std::string_view source,
                             const stepmania_parse_options_t& options,
                             std::vector<stepmania_parse_diagnostic_t>& diagnostics)
    -> song_document_t {
    const auto fields = parse_source(source, options.max_fields);
    validate_stepmania_source_options(options, fields.size());
    auto [song_fields, charts] = partition_stepmania_fields(fields, options);
    validate_ssc_version(song_fields, options.profile);
    if (charts.empty())
        fail(stepmania_parse_diagnostic_code_t::invalid_notes,
             "StepMania source contains no chart note maps", fields.size());
    leave_out_unsupported_charts(charts, options.profile, diagnostics);
    const auto source_bytes = std::make_shared<const std::vector<std::byte>>(bytes.begin(), bytes.end());
    auto song = make_stepmania_song(song_fields, options.profile, source_bytes);
    id_source_t ids;
    add_stepmania_music(song_fields, options, song, ids);
    std::size_t total_events{};
    keysound_context_t keysounds{read_keysound_list(song_fields, options.profile, diagnostics),
                                 song, ids, options, {}, {}};
    stepmania_parse_state_t context{
        options, ids, total_events, keysounds, diagnostics, options.profile, source_bytes};
    for (std::size_t index = 0; index < charts.size(); ++index)
        song.charts.push_back(parse_one_chart(context, charts[index], song_fields, index));
    add_stepmania_background(song_fields, options, song, ids, total_events);
    append_duplicate_song_field_warnings(song_fields, diagnostics);
    return song;
}

auto validate_input_bytes(std::span<const std::byte> bytes,
                          const stepmania_parse_options_t& options,
                          std::vector<stepmania_parse_diagnostic_t>& diagnostics)
    -> std::optional<std::string_view> {
    if (bytes.size() > options.max_source_bytes) {
        diagnostics.push_back({.severity=diagnostic_severity_t::error,
            .code=stepmania_parse_diagnostic_code_t::source_limit,
            .message="StepMania source exceeds the configured byte limit",
            .location={0, 0}});
        return std::nullopt;
    }
    const auto* data = reinterpret_cast<const char*>(bytes.data());
    auto source = std::string_view(data, bytes.size());
    if (const auto invalid = valid_utf8(source)) {
        diagnostics.push_back({.severity=diagnostic_severity_t::error,
            .code=stepmania_parse_diagnostic_code_t::invalid_encoding,
            .message="StepMania source is not valid UTF-8", .location={0, *invalid}});
        return std::nullopt;
    }
    if (source.starts_with("\xef\xbb\xbf")) source.remove_prefix(3);
    return source;
}

} // namespace

} // namespace wormedit::stepmania_detail

namespace wormedit {

auto parse_stepmania_bytes(std::span<const std::byte> bytes, stepmania_parse_options_t options)
    -> stepmania_parse_outcome_t {
    stepmania_parse_outcome_t result{};
    const auto source = stepmania_detail::validate_input_bytes(bytes, options, result.diagnostics);
    if (!source) return result;
    try {
        auto song = stepmania_detail::parse_stepmania_document(bytes, *source, options, result.diagnostics);
        if (result.ok()) result.value = std::move(song);
    } catch (const format_detail::format_failure_t<stepmania_parse_diagnostic_t>& failure) {
        result.diagnostics.push_back(failure.diagnostic);
    } catch (const std::bad_alloc&) {
        result.diagnostics.push_back({.severity=diagnostic_severity_t::error,
            .code=stepmania_parse_diagnostic_code_t::source_limit,
            .message="Insufficient memory within configured parser limits",
            .location={0, std::nullopt}});
    }
    return result;
}

} // namespace wormedit
