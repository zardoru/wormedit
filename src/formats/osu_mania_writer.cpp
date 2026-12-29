#include "osu_mania_internal.h"
#include <wormedit/core/storyboard.h>

namespace wormedit {

namespace osu_mania_detail {
namespace {

struct positioned_bpm_write_t {
    std::uint64_t row{};
    const bpm_event_t* event{};
    std::size_t insertion_order{};
};

struct positioned_scroll_write_t {
    std::uint64_t row{};
    const scroll_event_t* event{};
    std::size_t insertion_order{};
};

struct positioned_kiai_write_t {
    std::uint64_t row{};
    const kiai_event_t* event{};
    std::size_t insertion_order{};
};

struct osu_output_event_t {
    long double milliseconds{};
    std::uint64_t row{};
    std::size_t order{};
    std::size_t serial{};
    std::string line;
};

template <typename fail_t, typename account_t, typename timestamp_t, typename effects_t>
void append_osu_timing_line(std::vector<osu_output_event_t>& output,
                            std::set<std::uint64_t>& red_rows,
                            std::set<std::uint64_t>& timing_rows, std::size_t& serial,
                            std::uint64_t row, long double beat_length, std::uint32_t meter,
                            bool uninherited, std::size_t order,
                            std::array<std::int64_t, 3> sample_fields,
                            const measure_index_t& measures, timestamp_t&& timestamp_at_row,
                            effects_t&& effects_at, account_t&& account_event, fail_t&& fail) {
    const auto milliseconds = timestamp_at_row(row);
    if (!std::isfinite(milliseconds))
        fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
             "timing event time exceeds finite osu! numeric range", "timing");
    auto retained_effects = effects_at(row);
    if (uninherited) {
        constexpr std::uint32_t omit_first_barline_bit = 1U << 3U;
        const auto entry = std::ranges::lower_bound(
            measures.entries, row, {}, &measure_index_entry_t::absolute_begin_row);
        const bool boundary = entry != measures.entries.end() && entry->absolute_begin_row == row;
        if (boundary)
            retained_effects &= ~omit_first_barline_bit;
        else
            retained_effects |= omit_first_barline_bit;
    }
    const auto beat_text = format_double(beat_length);
    const auto time_text = format_double(milliseconds);
    if (beat_text.empty() || time_text.empty())
        fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
             "timing event cannot be serialized as a finite decimal", "timing");
    const auto line = time_text + "," + beat_text + "," + std::to_string(meter) + "," +
                      std::to_string(sample_fields[0]) + "," +
                      std::to_string(sample_fields[1]) + "," +
                      std::to_string(sample_fields[2]) + "," + (uninherited ? "1," : "0,") +
                      std::to_string(retained_effects);
    output.push_back({milliseconds, row, order, serial++, line});
    account_event();
    timing_rows.insert(row);
    if (uninherited) red_rows.insert(row);
}

struct passthrough_field_t {
    std::string section;
    std::string line;
};

auto rational_value(signed_rational_t value) -> std::optional<long double> {
    if (value.denominator == 0)
        return std::nullopt;
    const auto result =
        to_long_double(value);
    if (!std::isfinite(result))
        return std::nullopt;
    return result;
}

auto path_utf8(const std::filesystem::path& path) -> std::string {
    return text_util::path_utf8(path);
}

auto is_writer_safe_text(std::string_view value) -> bool {
    return value.find('\0') == std::string_view::npos &&
           value.find('\n') == std::string_view::npos &&
           value.find('\r') == std::string_view::npos && !valid_utf8(value).has_value();
}

auto is_writer_safe_key(std::string_view value) -> bool {
    if (value.empty())
        return false;
    return std::ranges::all_of(value, [](unsigned char character) {
        return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
               (character >= '0' && character <= '9') || character == '_' || character == '-';
    });
}

auto writer_round_ms(long double value) -> std::optional<std::int64_t> {
    if (!std::isfinite(value) ||
        value < static_cast<long double>(std::numeric_limits<std::int64_t>::min()) + 1.0L ||
        value > static_cast<long double>(std::numeric_limits<std::int64_t>::max()) - 1.0L)
        return std::nullopt;
    // Values are assembled from rational chart rows but represented here for
    // osu!'s decimal writer.  A mathematical half can land one long-double
    // ULP toward zero (for example 4 / 4000 * 60000 / 120).  Move one ULP
    // outward before rounding so its documented away-from-zero tie rule stays
    // stable across host libm implementations.
    const auto outward =
        std::nextafter(value, value < 0.0L ? -std::numeric_limits<long double>::infinity()
                                           : std::numeric_limits<long double>::infinity());
    const auto rounded = std::round(outward); // half ties move away from zero
    if (rounded < static_cast<long double>(std::numeric_limits<std::int64_t>::min()) ||
        rounded > static_cast<long double>(std::numeric_limits<std::int64_t>::max()))
        return std::nullopt;
    return static_cast<std::int64_t>(rounded);
}

auto osu_resource_path(const song_document_t& song, resource_id_t id, bool expect_audio)
    -> std::optional<std::string> {
    const auto resource = std::ranges::find(song.resources, id, &resource_entry_t::id);
    if (resource == song.resources.end())
        return std::nullopt;
    std::filesystem::path asset_path;
    if (expect_audio) {
        const auto asset =
            song.find_audio_asset(resource->asset);
        if (asset == nullptr)
            return std::nullopt;
        asset_path = asset->source_path;
    } else {
        const auto asset =
            std::ranges::find(song.visual_assets, resource->asset, &visual_asset_t::id);
        if (asset == song.visual_assets.end())
            return std::nullopt;
        asset_path = asset->source_path;
    }
    const auto name = path_utf8(asset_path);
    const auto safe = relative_path_from_chart_text(name);
    if (!safe || !is_writer_safe_text(name))
        return std::nullopt;
    return safe->generic_string();
}

struct retained_osu_time_t {
    long double value{};
    std::string spelling;
};

struct retained_osu_note_times_t {
    std::optional<retained_osu_time_t> head;
    std::optional<retained_osu_time_t> tail;
};

// Source-spelled event fields that the chart model has no slot for: background
// and video offsets, and the layer and volume of Sample events.
struct retained_osu_event_fields_t {
    std::unordered_map<std::uint64_t, std::string> offsets;
    std::unordered_map<std::uint64_t, std::string> samples;
};

auto retained_osu_event_fields(const chart_document_t& chart) -> retained_osu_event_fields_t {
    retained_osu_event_fields_t result;
    constexpr std::string_view prefix{"osu.event."};
    for (const auto& group : chart.metadata.format_groups) {
        if (group.family != format_family_t::osu_mania)
            continue;
        for (const auto& [key, value] : group.ordered_fields) {
            const auto key_view = std::string_view{key};
            if (!key_view.starts_with(prefix))
                continue;
            const auto dot = key_view.find('.', prefix.size());
            std::uint64_t id{};
            if (dot == std::string_view::npos ||
                !parse_integer(key_view.substr(prefix.size(), dot - prefix.size()), id))
                continue;
            const auto field = key_view.substr(dot + 1);
            if (field == "offset")
                result.offsets[id] = value;
            else if (field == "sample")
                result.samples[id] = value;
        }
    }
    return result;
}

// A retained "x,y" offset pair is reused only when both values are plain numbers.
auto retained_event_offsets(const retained_osu_event_fields_t& retained, std::uint64_t id)
    -> std::string {
    const auto found = retained.offsets.find(id);
    if (found == retained.offsets.end())
        return "0,0";
    const auto parts = split(found->second, ',');
    long double ignored{};
    if (parts.size() != 2 || !parse_number(parts[0], ignored) || !parse_number(parts[1], ignored))
        return "0,0";
    return found->second;
}

// Layer and volume of a Sample event; new events get layer 1 at full volume.
auto retained_sample_event_fields(const retained_osu_event_fields_t& retained, std::uint64_t id)
    -> std::pair<std::uint32_t, std::int64_t> {
    const auto found = retained.samples.find(id);
    if (found == retained.samples.end())
        return {1, 100};
    const auto parts = split(found->second, ',');
    std::uint32_t layer{};
    std::int64_t volume{};
    if (parts.size() != 2 || !parse_integer(parts[0], layer) || !parse_integer(parts[1], volume))
        return {1, 100};
    return {layer, volume};
}

auto embedded_storyboard_source_orders(const song_document_t& song)
    -> std::unordered_set<std::uint64_t> {
    std::unordered_set<std::uint64_t> orders;
    const auto collect_nodes = [&](auto&& self,
                                   const std::vector<storyboard_node_t>& nodes) -> void {
        for (const auto& node : nodes) {
            orders.insert(node.source_order);
            self(self, node.children);
        }
    };
    for (const auto& storyboard : song.storyboards) {
        if (!storyboard.model)
            continue;
        for (const auto& sprite : storyboard.model->sprites) {
            orders.insert(sprite.source_order);
            collect_nodes(collect_nodes, sprite.nodes);
        }
        for (const auto& line : storyboard.model->retained_top_level_lines)
            orders.insert(line.source_order);
    }
    return orders;
}

auto retained_osu_note_times(const chart_document_t& chart)
    -> std::unordered_map<std::uint64_t, retained_osu_note_times_t> {
    std::unordered_map<std::uint64_t, retained_osu_note_times_t> values;
    for (const auto& group : chart.metadata.format_groups) {
        if (group.family != format_family_t::osu_mania)
            continue;
        for (const auto& [key, value] : group.ordered_fields) {
            constexpr std::string_view prefix{"osu.hitobject."};
            const auto key_view = std::string_view{key};
            const bool is_head = key_view.ends_with(".time");
            const bool is_tail = key_view.ends_with(".end_time");
            if (!key_view.starts_with(prefix) || (!is_head && !is_tail))
                continue;
            const auto suffix_size =
                is_tail ? std::string_view{".end_time"}.size() : std::string_view{".time"}.size();
            const auto id_text =
                key_view.substr(prefix.size(), key_view.size() - prefix.size() - suffix_size);
            std::uint64_t id{};
            long double time{};
            if (parse_integer(id_text, id) && parse_number(value, time)) {
                auto& retained = values[id];
                if (is_tail)
                    retained.tail = retained_osu_time_t{time, value};
                else
                    retained.head = retained_osu_time_t{time, value};
            }
        }
    }
    return values;
}

void warn_omitted_passthrough(std::vector<osu_mania_write_diagnostic_t>& diagnostics,
                             std::string_view identity) {
    diagnostics.push_back({.severity = diagnostic_severity_t::warning,
                           .code = osu_mania_write_diagnostic_code_t::invalid_metadata,
                           .message = "unsafe retained osu! metadata was omitted",
                           .location = std::string(identity)});
}

void append_passthrough_event(std::vector<passthrough_field_t>& output,
                              std::vector<osu_mania_write_diagnostic_t>& diagnostics,
                              std::string_view identity, std::string_view key,
                              std::string_view value, bool is_storyboard_line) {
    if (is_storyboard_line) return;
    if (key != "[]" || !is_writer_safe_text(value) || value.empty() || value.front() == '[') {
        if (key == "[]") warn_omitted_passthrough(diagnostics, identity);
        return;
    }
    const auto comma = value.find(',');
    const auto kind = value.substr(0, comma);
    if (kind == "0" || kind == "Background" || kind == "1" || kind == "Video" ||
        kind == "Sample")
        return;
    output.push_back({"Events", std::string(value)});
}

auto is_writer_managed_field(std::string_view section, std::string_view key) -> bool {
    return (section == "General" && (key == "Mode" || key == "AudioFilename")) ||
           (section == "Editor" && key == "Bookmarks") ||
           (section == "Difficulty" && key == "CircleSize") ||
           (section == "Metadata" && (key == "Title" || key == "Artist" || key == "Creator" ||
                                      key == "Version" || key == "Tags"));
}

void append_passthrough_field(std::vector<passthrough_field_t>& output,
                              std::vector<osu_mania_write_diagnostic_t>& diagnostics,
                              std::string_view identity, std::string_view section,
                              std::string_view key, std::string_view value) {
    if (section == "HitObjects" || section == "TimingPoints") return;
    if (section == "Events") {
        append_passthrough_event(output, diagnostics, identity, key, value, false);
        return;
    }
    if (key == "[]") {
        if (section.empty() || !is_writer_safe_key(section) || !is_writer_safe_text(value) ||
            value.empty() || value.front() == '[') {
            warn_omitted_passthrough(diagnostics, identity);
            return;
        }
        output.push_back({std::string(section), std::string(value)});
        return;
    }
    if (!is_writer_safe_key(section) || !is_writer_safe_key(key) || !is_writer_safe_text(value)) {
        warn_omitted_passthrough(diagnostics, identity);
        return;
    }
    if (!is_writer_managed_field(section, key))
        output.push_back({std::string(section), std::string(key) + ":" + std::string(value)});
}

struct retained_field_identity_t {
    const std::vector<std::byte>* source{};
    std::size_t order{};
    std::pair<std::string, std::string> field;
};

auto record_retained_field(const format_metadata_t& group, std::size_t index,
                           std::vector<retained_field_identity_t>& retained,
                           std::string_view identity,
                           std::vector<osu_mania_write_diagnostic_t>& diagnostics) -> bool {
    if (index >= group.ordered_field_source_orders.size() || !group.encoding.original_bytes)
        return false;
    const auto order = group.ordered_field_source_orders[index];
    const auto existing = std::ranges::find_if(retained, [&](const auto& item) {
        return item.source == group.encoding.original_bytes.get() && item.order == order;
    });
    if (existing != retained.end()) {
        if (existing->field != group.ordered_fields[index])
            diagnostics.push_back({.severity = diagnostic_severity_t::error,
                                   .code = osu_mania_write_diagnostic_code_t::invalid_metadata,
                                   .message = "conflicting scoped copies of one retained osu! field",
                                   .location = std::string(identity)});
        return true;
    }
    retained.push_back({group.encoding.original_bytes.get(), order,
                        group.ordered_fields[index]});
    return false;
}

// A difficulty's own value replaces the song's, except that two equal copies of one imported line are
// one field, which keeps the place it had in the file.
auto is_replaced_by_difficulty(const format_metadata_t& group, std::size_t index, const chart_document_t& chart) -> bool {
    const auto& field = group.ordered_fields[index];
    if (field.first.starts_with("Events.") || field.first.ends_with(".[]")) return false;
    bool found{};
    for (const auto& own : chart.metadata.format_groups) {
        if (own.family != format_family_t::osu_mania) continue;
        const bool is_same_file = own.encoding.original_bytes &&
            own.encoding.original_bytes == group.encoding.original_bytes;
        if (is_same_file && std::ranges::contains(own.ordered_fields, field)) return false;
        found = found || std::ranges::contains(own.ordered_fields, field.first, &std::pair<std::string, std::string>::first);
    }
    return found;
}

auto passthrough_fields(const chart_document_t& chart, const song_document_t& song,
                        std::vector<osu_mania_write_diagnostic_t>& diagnostics)
    -> std::vector<passthrough_field_t> {
    std::vector<passthrough_field_t> result;
    const auto storyboard_source_orders = embedded_storyboard_source_orders(song);
    std::vector<const format_metadata_t*> groups;
    for (const auto& group : song.metadata.format_groups)
        if (group.family == format_family_t::osu_mania)
            groups.push_back(&group);
    const auto song_group_count = groups.size();
    for (const auto& group : chart.metadata.format_groups)
        if (group.family == format_family_t::osu_mania)
            groups.push_back(&group);
    std::vector<retained_field_identity_t> retained_fields;
    for (std::size_t group_index = 0; group_index < groups.size(); ++group_index) {
        const auto* group = groups[group_index];
        for (std::size_t index = 0; index < group->ordered_fields.size(); ++index) {
            const auto& [identity, value] = group->ordered_fields[index];
            if (group_index < song_group_count && is_replaced_by_difficulty(*group, index, chart)) continue;
            if (record_retained_field(*group, index, retained_fields, identity, diagnostics))
                continue;
            const auto dot = identity.find('.');
            if (dot == std::string::npos || identity.starts_with("osu."))
                continue;
            const auto section = std::string_view{identity}.substr(0, dot);
            const auto key = std::string_view{identity}.substr(dot + 1);
            if (section == "Events") {
                const bool storyboard_line =
                    key == "[]" && index < group->ordered_field_source_orders.size() &&
                    storyboard_source_orders.contains(group->ordered_field_source_orders[index]);
                append_passthrough_event(result, diagnostics, identity, key, value,
                                         storyboard_line);
            } else {
                append_passthrough_field(result, diagnostics, identity, section, key, value);
            }
        }
    }
    return result;
}

template <typename fail_t>
auto select_osu_chart(const song_document_t& song, const osu_mania_write_options_t& options,
                      fail_t&& fail) -> const chart_document_t* {
    if (!song.export_cuts.empty())
        fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
             "Export cuts require convert_document so chart transformation and generated audio are planned together.", "export_cuts");
    if (options.chart) {
        const auto found = song.read_chart(*options.chart);
        if (found == nullptr)
            fail(osu_mania_write_diagnostic_code_t::missing_chart,
                 "requested chart ID does not exist in this song", "charts");
        return &*found;
    }
    if (song.read_charts().size() == 1) return song.read_charts().front();
    fail(osu_mania_write_diagnostic_code_t::missing_chart,
         "select one chart because osu! stores one chart per .osu file", "charts");
    return nullptr;
}

template <typename fail_t>
auto validate_and_bake_osu_chart(const song_document_t& song, const chart_document_t& chart,
                                 fail_t&& fail) -> sv_recipe_export_bake_outcome_t {
    if (const auto* owner = song.find_bms_program(chart.id); owner && owner->prepared().program.has_control_flow())
        fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
            "Choose an explicit active projection before exporting scoped control flow to osu!mania.", "chart");
    const auto validation = validate_document(song);
    const auto invalid = std::ranges::find_if(validation, [](const auto& diagnostic) {
        return diagnostic.severity == diagnostic_severity_t::error;
    });
    if (invalid != validation.end())
        fail(osu_mania_write_diagnostic_code_t::invalid_document,
             "document failed core validation: " + invalid->message, "chart");
    auto baked = bake_sv_for_export(chart);
    if (!baked.value || !baked.diagnostics.empty())
        fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
             "SV recipe export bake failed: " + baked.diagnostics.front().message, "scrolls");
    return baked;
}

template <typename fail_t>
void inspect_osu_profile_groups(const std::vector<format_metadata_t>& groups,
                                std::optional<osu_mania_file_profile_t>& retained_profile,
                                fail_t&& fail) {
    for (const auto& group : groups) {
        if (group.family != format_family_t::osu_mania) continue;
        for (const auto& [key, value] : group.ordered_fields) {
            if (key != "osu.file_format") continue;
            std::uint32_t version{};
            if (!parse_integer(value, version) || !is_supported_osu_version(version))
                fail(osu_mania_write_diagnostic_code_t::invalid_metadata,
                     "retained osu! file-format profile is malformed or unsupported",
                     "osu.file_format");
            // Older stable charts are written as v14, the current stable format.
            const auto candidate = version == lazer_osu_version
                                       ? osu_mania_file_profile_t::lazer_v128
                                       : osu_mania_file_profile_t::stable_v14;
            if (retained_profile && *retained_profile != candidate)
                fail(osu_mania_write_diagnostic_code_t::invalid_metadata,
                     "retained osu! file-format profiles conflict", "osu.file_format");
            retained_profile = candidate;
        }
    }
}

template <typename fail_t>
auto select_osu_profile(const song_document_t& song, const chart_document_t& chart,
                        const osu_mania_write_options_t& options, fail_t&& fail)
    -> osu_mania_file_profile_t {
    std::optional<osu_mania_file_profile_t> retained_profile;
    inspect_osu_profile_groups(song.metadata.format_groups, retained_profile, fail);
    inspect_osu_profile_groups(chart.metadata.format_groups, retained_profile, fail);
    return options.profile.value_or(
        retained_profile.value_or(osu_mania_file_profile_t::stable_v14));
}

template <typename fail_t>
void validate_storyboard_retained_line(std::string_view text, fail_t&& fail) {
    const auto trimmed = trim(text);
    if (trimmed.size() >= 2 && trimmed.front() == '[' && trimmed.back() == ']')
        fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
             "storyboard retained lines cannot inject osu! section headers", "storyboards");
    const auto fields = osu_line::split_fields(text);
    if (fields.size() >= 4 && fields.front() == "Animation" &&
        !safe_relative_path_from_text(osu_line::clean_filename(fields[3])))
        fail(osu_mania_write_diagnostic_code_t::invalid_resource,
             "retained Animation event has an unsafe storyboard asset path", "storyboards");
}

template <typename fail_t>
void validate_storyboard_nodes(const storyboard_document_model_t& model, fail_t&& fail) {
    const auto validate_nodes = [&](auto&& self, const std::vector<storyboard_node_t>& nodes) -> void {
        for (const auto& node : nodes) {
            const auto trimmed = trim(node.retained_line);
            if (node.kind == storyboard_node_kind_t::retained_line && trimmed.size() >= 2 &&
                trimmed.front() == '[' && trimmed.back() == ']')
                fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                     "storyboard retained lines cannot inject osu! section headers", "storyboards");
            self(self, node.children);
        }
    };
    for (const auto& sprite : model.sprites) validate_nodes(validate_nodes, sprite.nodes);
}

template <typename fail_t>
auto emit_and_validate_osu_storyboard(const storyboard_document_model_t& model,
                                      const osu_mania_write_options_t& options, fail_t&& fail)
    -> std::optional<std::string> {
    const auto emitted = emit_osb(model, options.max_output_bytes);
    if (!emitted.value) {
        const bool bounded = std::ranges::any_of(emitted.diagnostics, [](const auto& diagnostic) {
            return diagnostic.code == storyboard_diagnostic_code_t::capacity_exceeded ||
                   diagnostic.code == storyboard_diagnostic_code_t::node_limit ||
                   diagnostic.code == storyboard_diagnostic_code_t::nesting_limit;
        });
        fail(bounded ? osu_mania_write_diagnostic_code_t::output_limit
                     : osu_mania_write_diagnostic_code_t::unsupported_feature,
             "structured storyboard cannot be emitted within the OSB limits", "storyboards");
    }
    const auto reparsed = parse_osb(*emitted.value,
                                    {.maximum_input_bytes = options.max_output_bytes,
                                     .maximum_lines = options.max_lines,
                                     .maximum_nodes =
                                         std::min<std::size_t>(options.max_events, 250'000)});
    if (!reparsed.value) {
        const bool bounded = std::ranges::any_of(reparsed.diagnostics, [](const auto& diagnostic) {
            return diagnostic.code == storyboard_diagnostic_code_t::input_too_large ||
                   diagnostic.code == storyboard_diagnostic_code_t::line_limit ||
                   diagnostic.code == storyboard_diagnostic_code_t::node_limit ||
                   diagnostic.code == storyboard_diagnostic_code_t::nesting_limit ||
                   diagnostic.code == storyboard_diagnostic_code_t::capacity_exceeded;
        });
        fail(bounded ? osu_mania_write_diagnostic_code_t::output_limit
                     : osu_mania_write_diagnostic_code_t::unsupported_feature,
             "emitted storyboard exceeds the configured re-import bounds", "storyboards");
    }
    if (!storyboard_semantically_equal(model, *reparsed.value))
        fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
             "structured storyboard does not semantically re-import from emitted OSB",
             "storyboards");
    return *emitted.value;
}

template <typename fail_t>
auto prepare_osu_storyboard(const song_document_t& song,
                            const osu_mania_write_options_t& options, fail_t&& fail)
    -> std::optional<std::string> {
    const storyboard_document_model_t* model{};
    for (const auto& storyboard : song.storyboards) {
        if (!storyboard.retained_source_lines.empty())
            fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                 "osu!mania cannot export storyboard source lines without an unambiguous "
                 "structured model",
                 "storyboards");
        if (!storyboard.model || (storyboard.model->sprites.empty() &&
                                  storyboard.model->retained_top_level_lines.empty()))
            continue;
        if (model)
            fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                 "osu!mania output cannot combine multiple difficulty storyboard documents",
                 "storyboards");
        if (song.charts.size() != 1)
            fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                 "song-level storyboard content has no chart ownership for multi-chart osu! "
                 "export",
                 "storyboards");
        for (const auto& sprite : storyboard.model->sprites)
            if (!safe_relative_path_from_text(sprite.path))
                fail(osu_mania_write_diagnostic_code_t::invalid_resource,
                     "storyboard sprite path must be a safe relative asset path", "storyboards");
        for (const auto& line : storyboard.model->retained_top_level_lines)
            validate_storyboard_retained_line(line.text, fail);
        validate_storyboard_nodes(*storyboard.model, fail);
        model = &*storyboard.model;
    }
    if (!model) return std::nullopt;
    return emit_and_validate_osu_storyboard(*model, options, fail);
}

struct osu_export_geometry_t {
    measure_index_t measures;
    std::vector<lane_id_t> ordered_lane_ids;
};

struct osu_bpm_group_t {
    std::uint64_t row{};
    signed_rational_t beats_per_minute;
    auto operator==(const osu_bpm_group_t&) const -> bool = default;
};

struct osu_bpm_timing_t {
    std::vector<positioned_bpm_write_t> events;
    std::vector<osu_bpm_group_t> groups;
    std::vector<long double> prefix_ms;
};

auto osu_bpm_group_before_or_at(const osu_bpm_timing_t& timing, std::uint64_t row)
    -> std::size_t;

template <typename fail_t>
auto positive_bpm_value(signed_rational_t value, fail_t&& fail) -> long double {
    const auto rational = rational_value(value);
    if (!rational || *rational <= 0.0L)
        fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
             "osu! timing requires finite positive BPM values", "bpms");
    return *rational;
}

template <typename fail_t>
auto build_osu_bpm_timing(const chart_document_t& chart, const measure_index_t& measures,
                          fail_t&& fail) -> osu_bpm_timing_t {
    osu_bpm_timing_t timing;
    timing.events.reserve(chart.bpms.size());
    for (std::size_t index = 0; index < chart.bpms.size(); ++index) {
        const auto& event = chart.bpms[index];
        const auto row = measures.row_of(event.position);
        if (!row)
            fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                 "BPM event lies outside chart geometry", "bpms");
        if (event.beats_per_minute.numerator <= 0 || event.beats_per_minute.denominator == 0)
            fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                 "osu! timing requires positive BPM values", "bpms");
        timing.events.push_back({*row, &event, index});
    }
    std::ranges::stable_sort(timing.events, [](const auto& left, const auto& right) {
        return std::tuple{left.row, left.event->provenance.source_order, left.insertion_order} <
               std::tuple{right.row, right.event->provenance.source_order,
                          right.insertion_order};
    });
    if (timing.events.empty())
        fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
             "osu!mania requires at least one BPM event", "bpms");
    for (const auto& event : timing.events) {
        if (!timing.groups.empty() && timing.groups.back().row == event.row)
            timing.groups.back().beats_per_minute = event.event->beats_per_minute;
        else
            timing.groups.emplace_back(event.row, event.event->beats_per_minute);
    }
    timing.prefix_ms.resize(timing.groups.size());
    std::uint64_t prefix_row{};
    long double elapsed{};
    std::size_t active{};
    for (std::size_t index = 0; index < timing.groups.size(); ++index) {
        const auto boundary = timing.groups[index].row;
        if (boundary < prefix_row)
            fail(osu_mania_write_diagnostic_code_t::invalid_document,
                 "BPM events are not ordered by chart position", "bpms");
        const auto beats = static_cast<long double>(boundary - prefix_row) * 4.0L /
                           static_cast<long double>(chart.divisions_per_standard_measure);
        elapsed += beats * 60'000.0L /
                   positive_bpm_value(timing.groups[active].beats_per_minute, fail);
        timing.prefix_ms[index] = elapsed;
        prefix_row = boundary;
        active = index;
    }
    return timing;
}

template <typename relative_time_t>
auto infer_osu_offset_ms(const chart_document_t& chart, const measure_index_t& measures,
                         const std::vector<positioned_bpm_write_t>& bpms,
                         const std::unordered_map<std::uint64_t, retained_osu_note_times_t>& retained,
                         relative_time_t&& relative_milliseconds_at) -> std::optional<long double> {
    const bool explicit_origin = std::ranges::any_of(chart.metadata.format_groups, [](const auto& group) {
        return group.family == format_family_t::osu_mania &&
               std::ranges::any_of(group.ordered_fields, [](const auto& field) {
                   return field.first == "osu.import.explicit_source_origin" && field.second == "1";
               });
    });
    if (explicit_origin) return std::nullopt;
    if (chart.source_family != format_family_t::osu_mania ||
        chart.beat_zero_audio_offset_seconds.numerator != 0)
        return std::nullopt;
    std::vector<long double> baselines;
    for (const auto& bpm : bpms) {
        if (bpm.event->provenance.source_field != "TimingPoints") continue;
        const auto parts = split(bpm.event->provenance.source_spelling, ',');
        long double source_ms{};
        if (!parts.empty() && parse_number(parts.front(), source_ms))
            baselines.push_back(source_ms - relative_milliseconds_at(bpm.row));
    }
    if (!baselines.empty()) {
        std::ranges::sort(baselines);
        return baselines[baselines.size() / 2];
    }
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) {
            const auto source = retained.find(note.id.value);
            const auto row = measures.row_of(note.position);
            if (source != retained.end() && source->second.head && row)
                baselines.push_back(source->second.head->value - relative_milliseconds_at(*row));
        }
    }
    if (baselines.empty()) return std::nullopt;
    std::ranges::sort(baselines);
    return baselines[baselines.size() / 2];
}

template <typename fail_t>
auto collect_osu_scroll_events(const chart_document_t& chart, const measure_index_t& measures,
                               fail_t&& fail) -> std::vector<positioned_scroll_write_t> {
    std::vector<positioned_scroll_write_t> events;
    events.reserve(chart.scrolls.size());
    for (std::size_t index = 0; index < chart.scrolls.size(); ++index) {
        const auto& event = chart.scrolls[index];
        const auto row = measures.row_of(event.position);
        if (!row)
            fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                 "scroll event lies outside chart geometry", "scrolls");
        if (event.multiplier.numerator <= 0 || event.multiplier.denominator == 0)
            fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                 "osu! inherited timing requires positive scroll multipliers", "scrolls");
        events.push_back({*row, &event, index});
    }
    std::ranges::stable_sort(events, [](const auto& left, const auto& right) {
        return std::tuple{left.row, left.event->provenance.source_order, left.insertion_order} <
               std::tuple{right.row, right.event->provenance.source_order,
                          right.insertion_order};
    });
    return events;
}

template <typename fail_t>
auto collect_osu_kiai_events(const chart_document_t& chart, const measure_index_t& measures,
                             fail_t&& fail) -> std::vector<positioned_kiai_write_t> {
    std::vector<positioned_kiai_write_t> events;
    events.reserve(chart.kiai.size());
    for (std::size_t index = 0; index < chart.kiai.size(); ++index) {
        const auto row = measures.row_of(chart.kiai[index].position);
        if (!row)
            fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                 "kiai event lies outside chart geometry", "kiai");
        events.push_back({*row, &chart.kiai[index], index});
    }
    std::ranges::stable_sort(events, [](const auto& left, const auto& right) {
        return std::tuple{left.row, left.event->provenance.source_order, left.insertion_order} <
               std::tuple{right.row, right.event->provenance.source_order,
                          right.insertion_order};
    });
    return events;
}

template <typename fail_t>
auto osu_meter_at(const chart_document_t& chart, const measure_index_t& measures,
                  std::uint64_t row, fail_t&& fail) -> std::uint32_t {
    const auto after = std::ranges::upper_bound(measures.entries, row, {},
                                                &measure_index_entry_t::absolute_begin_row);
    const auto index = after == measures.entries.begin()
                           ? std::size_t{0}
                           : static_cast<std::size_t>(std::distance(measures.entries.begin(), after) - 1);
    const auto& definition = chart.measures[index].definition;
    if (definition.meter) {
        if (definition.meter->denominator != 4 || definition.meter->numerator < 1 ||
            definition.meter->numerator > 32)
            fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                 "osu! timing points support time signatures with a 4 denominator and numerators "
                 "from 1 through 32",
                 "measures.meter");
        return definition.meter->numerator;
    }
    if (definition.length.denominator != 0 && definition.length.numerator <= UINT64_MAX / 4) {
        const auto quarter_beats = definition.length.numerator * 4;
        if (quarter_beats % definition.length.denominator == 0) {
            const auto inferred = quarter_beats / definition.length.denominator;
            if (inferred >= 1 && inferred <= 32) return static_cast<std::uint32_t>(inferred);
        }
    }
    return 4;
}

auto osu_timing_sample_fields(const source_provenance_t& provenance)
    -> std::array<std::int64_t, 3> {
    std::array<std::int64_t, 3> fields{0, 0, 100};
    const auto source = split(provenance.source_spelling, ',');
    if (source.size() < 6) return fields;
    for (std::size_t index = 0; index < fields.size(); ++index) {
        std::int64_t parsed{};
        if (parse_integer(source[index + 3], parsed)) fields[index] = parsed;
    }
    return fields;
}

auto active_scroll_multiplier(const std::vector<positioned_scroll_write_t>& scrolls,
                              std::uint64_t row) -> signed_rational_t {
    const auto after = std::ranges::upper_bound(scrolls, row, {}, &positioned_scroll_write_t::row);
    return after == scrolls.begin() ? signed_rational_t{1, 1} : std::prev(after)->event->multiplier;
}

// osu! returns SV to 1x at every red line, so an SV that continues across one needs a green line
// there. A scroll event on the row writes its own.
auto rows_needing_continued_sv(const std::vector<positioned_scroll_write_t>& scrolls,
                               const std::set<std::uint64_t>& red_rows)
    -> std::vector<std::uint64_t> {
    std::vector<std::uint64_t> rows;
    for (const auto row : red_rows) {
        if (std::ranges::binary_search(scrolls, row, {}, &positioned_scroll_write_t::row)) continue;
        if (to_double(active_scroll_multiplier(scrolls, row)) != 1.0) rows.push_back(row);
    }
    return rows;
}

template <typename timestamp_t, typename effects_t, typename sample_fields_t, typename account_t, typename fail_t>
void append_scroll_and_kiai_timing_lines(
    std::vector<osu_output_event_t>& output, const std::set<std::uint64_t>& red_rows,
    std::set<std::uint64_t>& timing_rows,
    std::size_t& serial, const measure_index_t& measures,
    const std::vector<positioned_scroll_write_t>& scrolls,
    const std::vector<positioned_kiai_write_t>& kiais, timestamp_t&& timestamp_at_row,
    effects_t&& effects_at, sample_fields_t&& sample_fields_at, account_t&& account_event, fail_t&& fail) {
    std::set<std::uint64_t> unused_red_rows;
    for (const auto& scroll : scrolls) {
        const auto value = rational_value(
            {scroll.event->multiplier.numerator, scroll.event->multiplier.denominator});
        if (!value || *value <= 0.0L)
            fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                 "osu! inherited timing requires positive finite scroll multipliers", "scrolls");
        append_osu_timing_line(output, unused_red_rows, timing_rows, serial, scroll.row,
                               -100.0L / *value, 4,
                               false,
                               scroll.event->provenance.source_order
                                   ? scroll.event->provenance.source_order
                                   : scroll.insertion_order,
                               sample_fields_at(scroll.row), measures,
                               timestamp_at_row, effects_at, account_event, fail);
    }
    // The highest order sorts these after the red line they follow.
    for (const auto row : rows_needing_continued_sv(scrolls, red_rows))
        append_osu_timing_line(output, unused_red_rows, timing_rows, serial, row,
                               -100.0L / to_long_double(active_scroll_multiplier(scrolls, row)), 4,
                               false, std::numeric_limits<std::size_t>::max(),
                               sample_fields_at(row), measures,
                               timestamp_at_row, effects_at, account_event, fail);
    for (const auto& kiai : kiais) {
        if (timing_rows.contains(kiai.row)) continue;
        const auto multiplier = rational_value(active_scroll_multiplier(scrolls, kiai.row));
        if (!multiplier || *multiplier <= 0.0L)
            fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                 "osu! inherited timing requires positive finite scroll multipliers", "scrolls");
        append_osu_timing_line(output, unused_red_rows, timing_rows, serial, kiai.row,
                               -100.0L / *multiplier, 4, false,
                               kiai.event->provenance.source_order
                                   ? kiai.event->provenance.source_order
                                   : kiai.insertion_order,
                               sample_fields_at(kiai.row), measures,
                               timestamp_at_row, effects_at, account_event, fail);
    }
}

// Sample-only rows use a green line carrying the active SV; a coincident red/SV line
// already carries the same fields and needs no extra point.
template<class Timestamp, class Effects, class Fields, class Account, class Fail>
void append_sample_control_timing_lines(std::vector<osu_output_event_t>& output,
    std::set<std::uint64_t>& timing_rows, std::size_t& serial, const chart_document_t& chart,
    const measure_index_t& measures, const std::vector<positioned_scroll_write_t>& scrolls,
    Timestamp timestamp_at_row, Effects effects_at, Fields sample_fields_at, Account account_event, Fail fail) {
    std::set<std::uint64_t> rows;
    const auto collect = [&](const auto& events) {
        for (const auto& event : events)
            if (const auto row = measures.row_of(event.position)) rows.insert(*row);
    };
    collect(chart.volumes);
    collect(chart.sample_sets);
    std::set<std::uint64_t> unused_red_rows;
    for (const auto row : rows) {
        if (timing_rows.contains(row)) continue;
        const auto sv = to_long_double(active_scroll_multiplier(scrolls, row));
        if (!std::isfinite(sv) || sv <= 0) fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
            "Sample-control timing lines require positive SV.", "scrolls");
        append_osu_timing_line(output, unused_red_rows, timing_rows, serial, row, -100.0L / sv,
            4, false, serial, sample_fields_at(row), measures, timestamp_at_row, effects_at, account_event, fail);
    }
}

// osu! repeats bar lines every `meter` beats from the last red line, so a measure start only
// needs its own red line when no red line exists yet, the meter changes, or the bar phase of
// the previous red line does not land on this row (BPM changes already carry their own line).
template <typename fail_t>
auto measure_start_needs_red_line(const chart_document_t& chart, const measure_index_t& measures,
                                  const std::set<std::uint64_t>& red_rows, std::uint64_t row,
                                  fail_t&& fail) -> bool {
    const auto after = red_rows.upper_bound(row);
    if (after == red_rows.begin()) return true;
    const auto previous = *std::prev(after);
    if (previous == row) return false;
    const auto meter = osu_meter_at(chart, measures, row, fail);
    if (osu_meter_at(chart, measures, previous, fail) != meter) return true;
    const auto bar_rows_times_four = std::uint64_t{meter} * chart.divisions_per_standard_measure;
    return (row - previous) * 4 % bar_rows_times_four != 0;
}

// A red line imported with a negative beat length has a positive BPM in the chart. It goes back out
// negative until its BPM is edited.
auto was_reversed(const bpm_event_t& event, long double beat_length) -> bool {
    constexpr auto import_tolerance = 0.02L;
    if (event.provenance.source_field != "TimingPoints") return false;
    const auto parts = split(event.provenance.source_spelling, ',');
    long double source{};
    return parts.size() > 1 && parse_number(parts[1], source) && source < 0.0L &&
           std::fabs(-source - beat_length) <= -source * import_tolerance;
}

template <typename timestamp_t, typename account_t, typename fail_t>
auto build_osu_timing_output(
    const chart_document_t& chart, const measure_index_t& measures,
    const osu_bpm_timing_t& bpm_timing, const std::vector<positioned_scroll_write_t>& scrolls,
    const std::vector<positioned_kiai_write_t>& kiais, timestamp_t&& timestamp_at_row,
    account_t&& account_event, std::size_t& serial, fail_t&& fail)
    -> std::vector<osu_output_event_t> {
    std::vector<osu_output_event_t> output;
    std::set<std::uint64_t> red_rows;
    std::set<std::uint64_t> timing_rows;
    const auto samples = osu_sample_context_index_t::from(chart);
    const auto sample_fields_at = [&](std::uint64_t row) {
        const auto position = measures.position_at(row);
        return samples && position ? samples->fields_at(*position) : std::array<std::int64_t, 3>{0, 0, 100};
    };
    const auto effects_at = [&](std::uint64_t row) {
        const auto after = std::ranges::upper_bound(kiais, row, {}, &positioned_kiai_write_t::row);
        if (after == kiais.begin()) return std::uint32_t{};
        const auto& event = *std::prev(after)->event;
        auto effects = event.retained_effect_bits;
        if (event.enabled)
            effects |= 1U;
        else
            effects &= ~1U;
        return effects;
    };
    for (const auto& bpm : bpm_timing.events) {
        const auto beat_length = 60'000.0L / positive_bpm_value(bpm.event->beats_per_minute, fail);
        append_osu_timing_line(output, red_rows, timing_rows, serial, bpm.row,
                               was_reversed(*bpm.event, beat_length) ? -beat_length : beat_length,
                               osu_meter_at(chart, measures, bpm.row, fail), true,
                               bpm.event->provenance.source_order
                                   ? bpm.event->provenance.source_order
                                   : bpm.insertion_order,
                               sample_fields_at(bpm.row), measures,
                               timestamp_at_row, effects_at, account_event, fail);
    }
    for (const auto& entry : measures.entries) {
        const auto row = entry.absolute_begin_row;
        if (!measure_start_needs_red_line(chart, measures, red_rows, row, fail)) continue;
        const auto active = osu_bpm_group_before_or_at(bpm_timing, row);
        append_osu_timing_line(
            output, red_rows, timing_rows, serial, row,
            60'000.0L / positive_bpm_value(bpm_timing.groups[active].beats_per_minute, fail),
            osu_meter_at(chart, measures, row, fail), true,
            entry.id.value ? static_cast<std::size_t>(entry.id.value) : serial,
            sample_fields_at(row), measures, timestamp_at_row, effects_at, account_event, fail);
    }
    append_scroll_and_kiai_timing_lines(output, red_rows, timing_rows, serial, measures, scrolls, kiais,
                                        timestamp_at_row, effects_at, sample_fields_at, account_event, fail);
    append_sample_control_timing_lines(output, timing_rows, serial, chart, measures, scrolls,
        timestamp_at_row, effects_at, sample_fields_at, account_event, fail);
    std::ranges::stable_sort(output, [](const auto& left, const auto& right) {
        return std::tuple{left.milliseconds, left.row, left.order, left.serial} <
               std::tuple{right.milliseconds, right.row, right.order, right.serial};
    });
    return output;
}

auto osu_bpm_group_before_or_at(const osu_bpm_timing_t& timing, std::uint64_t row)
    -> std::size_t {
    const auto after = std::ranges::upper_bound(
        timing.groups, row, {}, &osu_bpm_group_t::row);
    return after == timing.groups.begin()
               ? std::size_t{0}
               : static_cast<std::size_t>(std::distance(timing.groups.begin(), after) - 1);
}

template <typename fail_t>
auto osu_relative_milliseconds(const osu_bpm_timing_t& timing, std::uint64_t row,
                               std::uint64_t divisions, fail_t&& fail) -> long double {
    if (row < timing.groups.front().row) {
        const auto beats = static_cast<long double>(row) * 4.0L /
                           static_cast<long double>(divisions);
        return beats * 60'000.0L / positive_bpm_value(timing.groups.front().beats_per_minute, fail);
    }
    const auto active = osu_bpm_group_before_or_at(timing, row);
    const auto beats = static_cast<long double>(row - timing.groups[active].row) * 4.0L /
                       static_cast<long double>(divisions);
    return timing.prefix_ms[active] +
           beats * 60'000.0L / positive_bpm_value(timing.groups[active].beats_per_minute, fail);
}

template <typename fail_t, typename warn_t>
void validate_osu_chart_features(const chart_document_t& chart,
                                 const osu_mania_write_options_t& options, fail_t&& fail,
                                 warn_t&& warn) {
    if (chart.measures.empty())
        fail(osu_mania_write_diagnostic_code_t::invalid_document,
             "osu!mania requires at least one chart measure", "measures");
    if (chart.measures.size() > options.max_measures)
        fail(osu_mania_write_diagnostic_code_t::output_limit,
             "chart measure count exceeds the configured export bound", "measures");
    const bool unsupported = !chart.pauses.empty() || !chart.warps.empty() ||
                             !chart.speeds.empty() || chart.bms_control_tree ||
                             !chart.active_branch_selection.empty();
    if (unsupported)
        fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
             "osu!mania cannot represent pauses, warps, speed curves, or conditional branches",
             "chart");
    if (!chart.sections.empty())
        warn(osu_mania_write_diagnostic_code_t::lossy_transform,
             "osu!mania has no named sections; they are omitted", "sections");
    if (chart.beat_zero_audio_offset_seconds.denominator == 0)
        fail(osu_mania_write_diagnostic_code_t::invalid_document,
             "beat-zero audio offset has a zero denominator", "beat_zero_audio_offset_seconds");
    const bool semantic_layers = chart.semantic_layers.size() != 0 ||
                                 std::ranges::any_of(chart.measures, [](const auto& measure) {
                                     return std::ranges::any_of(measure.notes, [](const auto& note) {
                                         return !note.semantic_layers.empty();
                                     });
                                 });
    if (semantic_layers)
        warn(osu_mania_write_diagnostic_code_t::lossy_transform,
             "semantic note layers were flattened while preserving each note's gameplay kind",
             "semantic_layers");
}

template <typename fail_t>
auto build_osu_measure_index(const chart_document_t& chart,
                             const osu_mania_write_options_t& options, fail_t&& fail)
    -> measure_index_t {
    const auto built = measure_index_t::from(chart);
    if (!built.has_value())
        fail(osu_mania_write_diagnostic_code_t::invalid_document,
             "chart measure geometry is invalid", "measures");
    const auto& measures = built.value();
    if (chart.divisions_per_standard_measure == 0 || measures.total_rows == 0)
        fail(osu_mania_write_diagnostic_code_t::invalid_document,
             "chart must have a positive row resolution", "divisions_per_standard_measure");
    for (const auto& entry : measures.entries)
        if (entry.row_capacity > options.max_rows_per_measure)
            fail(osu_mania_write_diagnostic_code_t::output_limit,
                 "measure row capacity exceeds the configured export bound", "measures");
    return measures;
}

template <typename fail_t>
auto normalize_osu_layout(const lane_layout_t& layout, fail_t&& fail) -> std::vector<lane_id_t> {
    if (layout.lanes.empty() || layout.lanes.size() > maximum_osu_mania_keys)
        fail(osu_mania_write_diagnostic_code_t::invalid_layout,
             "osu!mania supports integer lane counts from 1 through 18", "lane_layouts");
    std::vector<const lane_definition_t*> ordered(layout.lanes.size());
    for (const auto& lane : layout.lanes) {
        if (lane.display_order >= ordered.size() || ordered[lane.display_order])
            fail(osu_mania_write_diagnostic_code_t::invalid_layout,
                 "lane display order must be unique and contiguous", "lane_layouts");
        if (lane.role != lane_role_t::playable)
            fail(osu_mania_write_diagnostic_code_t::invalid_layout,
                 "osu!mania lane layouts can contain playable lanes only", "lane_layouts");
        ordered[lane.display_order] = &lane;
    }
    std::vector<lane_id_t> ids;
    ids.reserve(ordered.size());
    for (const auto* lane : ordered) {
        if (!lane)
            fail(osu_mania_write_diagnostic_code_t::invalid_layout,
                 "lane display order has a gap", "lane_layouts");
        ids.push_back(lane->id);
    }
    return ids;
}

template <typename fail_t>
auto build_osu_export_geometry(const chart_document_t& chart,
                               const osu_mania_write_options_t& options, fail_t&& fail)
    -> osu_export_geometry_t {
    if (chart.lane_layouts.empty())
        fail(osu_mania_write_diagnostic_code_t::invalid_layout,
             "osu!mania export requires an explicit lane layout", "lane_layouts");
    auto ordered_lane_ids = normalize_osu_layout(chart.lane_layouts.front().layout, fail);
    for (const auto& segment : chart.lane_layouts)
        if (normalize_osu_layout(segment.layout, fail) != ordered_lane_ids)
            fail(osu_mania_write_diagnostic_code_t::invalid_layout,
                 "osu!mania requires one stable lane order for the entire chart", "lane_layouts");
    return {.measures = build_osu_measure_index(chart, options, fail),
            .ordered_lane_ids = std::move(ordered_lane_ids)};
}

template <typename fail_t>
void append_osu_output_line(std::string& output, std::size_t& output_lines,
                            const osu_mania_write_options_t& options, std::string_view line,
                            fail_t&& fail) {
    if (output_lines >= options.max_lines || line.size() >= options.max_output_bytes ||
        output.size() > options.max_output_bytes - line.size() - 1)
        fail(osu_mania_write_diagnostic_code_t::output_limit,
             "osu! output exceeds the configured byte or line limit", "output");
    output.append(line);
    output.push_back('\n');
    ++output_lines;
}

template <typename append_line_t>
void append_osu_section(const std::vector<passthrough_field_t>& fields,
                        std::string_view section, append_line_t&& append_line) {
    append_line("[" + std::string(section) + "]");
    for (const auto& field : fields)
        if (field.section == section) append_line(field.line);
}

auto osu_bookmarks_text(const std::vector<std::int64_t>& bookmarks) -> std::string {
    std::string line{"Bookmarks: "};
    for (std::size_t index = 0; index < bookmarks.size(); ++index) {
        if (index != 0) line.push_back(',');
        line += std::to_string(bookmarks[index]);
    }
    return line;
}

template <typename fail_t>
auto collect_osu_music_files(const song_document_t& song, const chart_document_t& chart, fail_t&& fail)
    -> std::vector<std::string> {
    if (const auto& music = chart.metadata.overrides.value(inherited_metadata_field_t::music)) {
        return music->empty() ? std::vector<std::string>{} : std::vector<std::string>{*music};
    }
    std::vector<std::string> files;
    for (const auto& resource : song.resources) {
        if (std::ranges::find(resource.roles, resource_role_t::music) == resource.roles.end())
            continue;
        const auto name = osu_resource_path(song, resource.id, true);
        if (!name)
            fail(osu_mania_write_diagnostic_code_t::invalid_resource,
                 "music resource refers to an unsafe or missing audio asset",
                 "General.AudioFilename");
        if (std::ranges::find(files, *name) == files.end()) files.push_back(*name);
    }
    if (files.size() > 1)
        fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
             "osu! General.AudioFilename can represent only one music resource",
             "General.AudioFilename");
    return files;
}

template <typename fail_t>
auto collect_osu_tags(const song_document_t& song, const chart_document_t& chart,
                      fail_t&& fail) -> std::string {
    const auto override_diagnostics = validate_metadata_overrides(chart.metadata.overrides, format_family_t::osu_mania);
    if (!override_diagnostics.empty()) fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
        override_diagnostics.front().message, "metadata.overrides");
    const auto check = [&](std::string_view value, std::string_view field) {
        if (!is_writer_safe_text(value))
            fail(osu_mania_write_diagnostic_code_t::invalid_metadata,
                 "metadata cannot contain newlines or NUL bytes", std::string(field));
    };
    check(chart.metadata.overrides.resolve(inherited_metadata_field_t::title, song.metadata.title), "Metadata.Title");
    check(chart.metadata.overrides.resolve(inherited_metadata_field_t::artist, song.metadata.artist), "Metadata.Artist");
    check(chart.metadata.name, "Metadata.Version");
    check(chart.metadata.author, "Metadata.Creator");
    std::string tags;
    for (const auto& tag : song.metadata.ordered_search_tags) {
        check(tag, "Metadata.Tags");
        const bool invalid = tag.empty() || std::ranges::any_of(tag, [](unsigned char character) {
            return character == ' ' || character == '\t';
        });
        if (invalid)
            fail(osu_mania_write_diagnostic_code_t::invalid_metadata,
                 "osu! tags must be nonempty whitespace-free tokens", "Metadata.Tags");
        if (!tags.empty()) tags.push_back(' ');
        tags += tag;
    }
    return tags;
}

auto osu_audio_line(const std::vector<std::string>& music_files) -> std::string {
    return "AudioFilename: " + (music_files.empty() ? std::string{osu_virtual_audio} : music_files.front());
}

template <typename account_t>
void account_osu_metadata(const std::vector<std::string>& music_files,
                          const std::vector<std::int64_t>& bookmarks, const song_document_t& song,
                          const chart_document_t& chart, std::string_view tags, std::size_t keys,
                          const std::vector<passthrough_field_t>& fields, account_t&& account) {
    account(osu_audio_line(music_files));
    account("Mode: 3");
    if (!bookmarks.empty()) account(osu_bookmarks_text(bookmarks));
    account("Title:" + std::string{chart.metadata.overrides.resolve(inherited_metadata_field_t::title, song.metadata.title)});
    account("Artist:" + std::string{chart.metadata.overrides.resolve(inherited_metadata_field_t::artist, song.metadata.artist)});
    account("Creator:" + chart.metadata.author);
    account("Version:" + chart.metadata.name);
    if (!tags.empty()) account("Tags:" + std::string(tags));
    account("CircleSize:" + std::to_string(keys));
    for (const auto& field : fields)
        if (field.section != "Events" && field.section != "TimingPoints" &&
            field.section != "HitObjects")
            account(field.line);
}

// Layout selection owns SpecialStyle for the two supported split-key modes.
// Other counts retain their original metadata, including unknown style values.
void project_osu_specialstyle_field(const chart_document_t& chart,
                                    std::vector<passthrough_field_t>& fields) {
    if (chart.lane_layouts.empty()) return;
    const auto& layout = chart.lane_layouts.front().layout;
    const auto keys = layout.lanes.size();
    if (keys != 12 && keys != 16) return;
    const auto base = "osu-mania-" + std::to_string(keys) + "k";
    if (layout.profile_id != base && layout.profile_id != base + "-specialstyle") return;
    std::erase_if(fields, [](const auto& field) {
        if (field.section != "General") return false;
        const auto colon = field.line.find(':');
        return trim(field.line.substr(0, colon)) == "SpecialStyle";
    });
    fields.push_back({"General", layout.profile_id == base ? "SpecialStyle:0" : "SpecialStyle:1"});
}

// The typed preview owns PreviewTime. A retained line is reused while it still
// encodes the effective preview, keeping its position and spelling. A length,
// which osu! cannot store, is reported.
void project_osu_preview_field(const song_document_t& song, const chart_document_t& chart,
                               std::vector<passthrough_field_t>& fields,
                               std::vector<osu_mania_write_diagnostic_t>& diagnostics) {
    const auto& preview = song.effective_preview(chart);
    const auto is_preview_line = [](const passthrough_field_t& field) {
        const auto colon = field.line.find(':');
        return field.section == "General" && colon != std::string::npos &&
               trim(field.line.substr(0, colon)) == "PreviewTime";
    };
    const auto retained = std::ranges::find_if(fields, is_preview_line);
    const auto is_current = retained != fields.end() &&
        song_preview_t::from_osu_preview_time(
            std::string_view{retained->line}.substr(retained->line.find(':') + 1)) == preview;
    if (!is_current) {
        std::erase_if(fields, is_preview_line);
        if (preview) fields.push_back({"General", "PreviewTime: " + preview->osu_preview_time_text()});
    }
    if (preview && preview->length_milliseconds)
        diagnostics.push_back({.severity = diagnostic_severity_t::warning,
                               .code = osu_mania_write_diagnostic_code_t::lossy_transform,
                               .message = "osu! stores only the preview start; the preview length is not exported",
                               .location = std::string{osu_preview_time_field}});
}

template <typename append_line_t>
void append_osu_metadata_sections(const song_document_t& song, const chart_document_t& chart,
                                 const std::vector<std::string>& music_files,
                                 const std::vector<std::int64_t>& bookmarks, std::string_view tags,
                                 std::size_t keys,
                                 const std::vector<passthrough_field_t>& fields,
                                 append_line_t&& append_line) {
    append_osu_section(fields, "General", append_line);
    append_line(osu_audio_line(music_files));
    append_line("Mode: 3");
    append_osu_section(fields, "Editor", append_line);
    if (!bookmarks.empty()) append_line(osu_bookmarks_text(bookmarks));
    append_osu_section(fields, "Metadata", append_line);
    append_line("Title:" + std::string{chart.metadata.overrides.resolve(inherited_metadata_field_t::title, song.metadata.title)});
    append_line("Artist:" + std::string{chart.metadata.overrides.resolve(inherited_metadata_field_t::artist, song.metadata.artist)});
    append_line("Creator:" + chart.metadata.author);
    append_line("Version:" + chart.metadata.name);
    if (!tags.empty()) append_line("Tags:" + std::string(tags));
    append_osu_section(fields, "Difficulty", append_line);
    append_line("CircleSize:" + std::to_string(keys));
}

template <typename append_line_t, typename account_t>
void append_osu_event_sections(const std::vector<passthrough_field_t>& fields,
                               std::vector<osu_output_event_t>& event_output,
                               const std::optional<std::string>& storyboard_output,
                               append_line_t&& append_line, account_t&& account_event) {
    for (const auto& field : fields)
        if (field.section == "Events") account_event();
    append_osu_section(fields, "Events", append_line);
    std::ranges::stable_sort(event_output, [](const auto& left, const auto& right) {
        return std::tuple{left.milliseconds, left.row, left.order, left.serial} <
               std::tuple{right.milliseconds, right.row, right.order, right.serial};
    });
    if (storyboard_output) {
        std::size_t offset{};
        while (offset < storyboard_output->size()) {
            const auto newline = storyboard_output->find('\n', offset);
            const auto end = newline == std::string::npos ? storyboard_output->size() : newline;
            append_line(std::string_view{*storyboard_output}.substr(offset, end - offset));
            account_event();
            if (newline == std::string::npos) break;
            offset = newline + 1;
        }
    }
    for (const auto& event : event_output) append_line(event.line);
}

template <typename append_line_t>
void append_osu_unknown_sections(const std::vector<passthrough_field_t>& fields,
                                 append_line_t&& append_line) {
    std::vector<std::string> sections;
    for (const auto& field : fields) {
        const auto known = field.section == "General" || field.section == "Editor" ||
                           field.section == "Metadata" || field.section == "Difficulty" ||
                           field.section == "Events" || field.section == "TimingPoints" ||
                           field.section == "HitObjects" || field.section == "Colours";
        if (known) continue;
        if (std::ranges::find(sections, field.section) == sections.end())
            sections.push_back(field.section);
    }
    if (std::ranges::any_of(fields, [](const auto& field) { return field.section == "Colours"; }))
        append_osu_section(fields, "Colours", append_line);
    for (const auto& section : sections) append_osu_section(fields, section, append_line);
}

template <typename fail_t, typename account_t>
auto assemble_osu_output(const song_document_t& song, const chart_document_t& chart,
                         const osu_mania_write_options_t& options,
                         osu_mania_file_profile_t profile,
                         const std::vector<std::string>& music_files,
                         const std::vector<std::int64_t>& bookmarks, std::string_view tags,
                         std::size_t keys, const std::vector<passthrough_field_t>& fields,
                         std::vector<osu_output_event_t>& events,
                         const std::vector<osu_output_event_t>& timing,
                         const std::vector<osu_output_event_t>& hits,
                         const std::optional<std::string>& storyboard, account_t&& account_event,
                         fail_t&& fail) -> std::string {
    std::string output;
    std::size_t output_lines{};
    const auto append_line = [&](std::string_view line) {
        append_osu_output_line(output, output_lines, options, line, fail);
    };
    append_line(profile == osu_mania_file_profile_t::lazer_v128 ? "osu file format v128"
                                                                : "osu file format v14");
    append_osu_metadata_sections(song, chart, music_files, bookmarks, tags, keys, fields,
                                 append_line);
    append_osu_event_sections(fields, events, storyboard, append_line, account_event);
    append_osu_section(fields, "TimingPoints", append_line);
    for (const auto& event : timing) append_line(event.line);
    append_osu_section(fields, "HitObjects", append_line);
    for (const auto& event : hits) append_line(event.line);
    append_osu_unknown_sections(fields, append_line);
    return output;
}

struct osu_serialized_time_t {
    long double value{};
    std::string text;
};

struct osu_note_row_t {
    std::uint64_t row{};
    // To the next row of the usual grid, or to the next row for a note between those.
    std::uint64_t spacing{1};

    static auto from(std::uint64_t row, std::uint64_t row_in_measure, std::uint64_t divisions) -> osu_note_row_t {
        const auto step = divisions / default_divisions_per_standard_measure;
        const bool on_usual_grid = divisions % default_divisions_per_standard_measure == 0 && step > 0 &&
                                   row_in_measure % step == 0;
        return {row, on_usual_grid ? step : 1};
    }
};

struct osu_note_sample_t {
    std::int64_t hit_sound{};
    std::array<std::string, 4> values{"0", "0", "0", "0"};
    std::string field;
};

// An imported whole millisecond still names an unmoved note when its row is the
// nearest to it. Recomputing would round the row's exact time, which can land a
// millisecond away from the source. On a fine grid, import puts notes on the rows of
// the usual grid, so those compare with their neighbours there.
template <typename timestamp_t>
auto is_retained_time_on_row(osu_note_row_t at, const retained_osu_time_t& retained,
                             timestamp_t&& timestamp_at_row) -> bool {
    const auto [row, spacing] = at;
    if (std::floor(retained.value) != retained.value) return false;
    const auto distance = std::fabs(timestamp_at_row(row) - retained.value);
    if (distance >= 1.0L) return false;
    if (row >= spacing && std::fabs(timestamp_at_row(row - spacing) - retained.value) <= distance) return false;
    return std::fabs(timestamp_at_row(row + spacing) - retained.value) > distance;
}

template <typename timestamp_t, typename fail_t>
auto serialize_osu_note_time(osu_note_row_t at,
                             std::optional<retained_osu_time_t> retained, bool lazer_profile,
                             bool& rounded_hit_time, timestamp_t&& timestamp_at_row,
                             fail_t&& fail) -> osu_serialized_time_t {
    const auto exact = timestamp_at_row(at.row);
    if (lazer_profile) {
        if (!std::isfinite(exact) || exact < -86'400'000.0L || exact > 604'800'000.0L)
            fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                 "hit-object time is outside the supported lazer decimal range", "HitObjects.time");
        if (retained && std::fabs(exact - retained->value) <= 1.0e-10L)
            return {exact, retained->spelling};
        auto text = format_double(exact);
        if (text.empty())
            fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                 "hit-object time cannot be serialized as a finite decimal", "HitObjects.time");
        return {exact, std::move(text)};
    }
    if (retained && is_retained_time_on_row(at, *retained, timestamp_at_row))
        return {retained->value, retained->spelling};
    const auto rounded = writer_round_ms(exact);
    if (!rounded)
        fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
             "hit-object time is outside the supported integer millisecond range", "HitObjects.time");
    if (std::fabs(exact - static_cast<long double>(*rounded)) > 1.0e-10L)
        rounded_hit_time = true;
    return {static_cast<long double>(*rounded), std::to_string(*rounded)};
}

auto retained_osu_note_sample(const note_t& note, bool hold) -> osu_note_sample_t {
    osu_note_sample_t sample;
    if (const auto raw = osu_line::split_fields(note.provenance.source_spelling); raw.size() >= 5) {
        std::int64_t parsed{};
        if (parse_integer(raw[4], parsed)) sample.hit_sound = parsed;
        if (raw.size() >= 6) {
            const auto original = split(raw[5], ':');
            const auto offset = hold ? std::size_t{1} : std::size_t{0};
            for (std::size_t index = 0; index < sample.values.size(); ++index) {
                if (offset + index >= original.size()) break;
                std::int64_t parsed_value{};
                if (parse_integer(original[offset + index], parsed_value))
                    sample.values[index] = std::string(original[offset + index]);
            }
        }
    }
    return sample;
}

void apply_osu_sample_values(osu_note_sample_t& sample, const osu_hitsample_t& typed) {
    sample.hit_sound = (sample.hit_sound & 1) | typed.additions();
    const std::array<std::int64_t, 4> values{
        static_cast<std::int64_t>(typed.normal_set),
        static_cast<std::int64_t>(typed.addition_set), typed.custom_index, typed.volume};
    for (std::size_t index = 0; index < values.size(); ++index) {
        std::int64_t retained{};
        if (!parse_integer(sample.values[index], retained) || retained != values[index])
            sample.values[index] = std::to_string(values[index]);
    }
}

template <typename fail_t>
auto build_osu_note_sample(const note_t& note, const song_document_t& song, bool hold,
                           const osu_row_volumes_t& row_volumes,
                           fail_t&& fail) -> osu_note_sample_t {
    auto sample = retained_osu_note_sample(note, hold);
    std::string filename;
    if (note.osu_hitsample) {
        if (!note.osu_hitsample->is_valid())
            fail(osu_mania_write_diagnostic_code_t::invalid_document,
                 "note has invalid osu! hitsample settings", "HitObjects.hitSample");
        apply_osu_sample_values(sample, *note.osu_hitsample);
        filename = note.osu_hitsample->filename;
    }
    if (const auto* share = row_volumes.find(note.id)) sample.values[3] = std::to_string(share->volume);
    if (note.sound) {
        const auto name = osu_resource_path(song, *note.sound, true);
        if (!name || name->find_first_of(":,") != std::string::npos)
            fail(osu_mania_write_diagnostic_code_t::invalid_resource,
                 "note sample must refer to a safe relative audio asset whose path contains no "
                 "colon or comma",
                 "HitObjects.hitSample");
        filename = *name;
    }
    if (!filename.empty() || std::ranges::any_of(sample.values, [](const auto& value) { return value != "0"; })) {
        sample.field = sample.values[0] + ":" + sample.values[1] + ":" + sample.values[2] +
                       ":" + sample.values[3] + ":" + filename;
    }
    return sample;
}

template <typename timestamp_t, typename fail_t, typename warn_t, typename account_t>
auto serialize_osu_note(const note_t& note, std::uint64_t begin_row, std::uint64_t divisions, std::size_t lane,
                        std::size_t keys, const song_document_t& song,
                        const osu_row_volumes_t& row_volumes, const measure_index_t& measures,
                        const std::unordered_map<std::uint64_t, retained_osu_note_times_t>& retained,
                        bool lazer_profile, bool& rounded_hit_time, timestamp_t&& timestamp_at_row,
                        std::size_t serial, account_t&& account_event, fail_t&& fail,
                        warn_t&& warn) -> osu_output_event_t {
    const bool hold = note.kind == note_kind_t::hold || note.kind == note_kind_t::roll;
    if (note.kind != note_kind_t::tap && !hold)
        fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
             "osu!mania supports tap and hold hit objects only", "HitObjects.type");
    if (hold != note.end.has_value())
        fail(osu_mania_write_diagnostic_code_t::invalid_document,
             "hold notes require a tail and tap notes cannot have one", "HitObjects.end");
    if (note.kind == note_kind_t::roll)
        warn(osu_mania_write_diagnostic_code_t::lossy_transform,
             "roll was exported as an osu!mania hold", "HitObjects.type");
    const auto source = retained.find(note.id.value);
    const auto head = serialize_osu_note_time(
        osu_note_row_t::from(begin_row, note.position.row, divisions),
        source == retained.end() ? std::nullopt : source->second.head, lazer_profile,
        rounded_hit_time, timestamp_at_row, fail);
    std::optional<osu_serialized_time_t> tail;
    if (note.end) {
        const auto end_row = measures.row_of(*note.end);
        if (!end_row || *end_row < begin_row)
            fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                 "hold tail lies before its head or outside chart geometry", "HitObjects.end");
        tail = serialize_osu_note_time(
            osu_note_row_t::from(*end_row, note.end->row, divisions),
            source == retained.end() ? std::nullopt : source->second.tail,
            lazer_profile, rounded_hit_time, timestamp_at_row, fail);
        if (tail->value < head.value)
            fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                 lazer_profile ? "decimal serialization would place a hold tail before its head"
                               : "millisecond rounding would place a hold tail before its head",
                 "HitObjects.end");
        if (tail->value > 604'800'000.0L)
            fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                 "hold tail is outside this codec's supported osu! range", "HitObjects.end");
    }
    const auto sample = build_osu_note_sample(note, song, hold, row_volumes, fail);
    const auto x = static_cast<std::uint64_t>(
        ((static_cast<unsigned long long>(lane) * 2ULL + 1ULL) * 256ULL) / keys);
    std::string line = std::to_string(x) + ",192," + head.text + "," +
                       std::to_string(hold ? 128 : 1) + "," +
                       std::to_string(sample.hit_sound) + ",";
    if (tail)
        line += tail->text + ":" + sample.field;
    else
        line += sample.field;
    account_event();
    return {head.value, begin_row, serial, serial, std::move(line)};
}

template <typename timestamp_t, typename fail_t>
auto osu_event_time(std::uint64_t row, std::string_view field, bool lazer_profile,
                    timestamp_t&& timestamp_at_row, fail_t&& fail) -> osu_serialized_time_t {
    const auto exact = timestamp_at_row(row);
    if (lazer_profile) {
        auto text = format_double(exact);
        if (!std::isfinite(exact) || text.empty())
            fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                 "event time cannot be serialized as a finite lazer decimal", std::string(field));
        return {exact, std::move(text)};
    }
    const auto rounded = writer_round_ms(exact);
    if (!rounded)
        fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
             "event time is outside the integer millisecond range", std::string(field));
    return {static_cast<long double>(*rounded), std::to_string(*rounded)};
}

template <typename timestamp_t, typename fail_t, typename account_t>
void append_osu_sample_event(std::vector<osu_output_event_t>& output, std::size_t& serial,
                             const measure_index_t& measures, const song_document_t& song,
                             local_position_t position, resource_id_t resource, std::size_t order,
                             std::uint32_t layer, std::int64_t volume, bool lazer_profile,
                             timestamp_t&& timestamp_at_row, account_t&& account_event,
                             fail_t&& fail) {
    const auto row = measures.row_of(position);
    if (!row)
        fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
             "sample event lies outside chart geometry", "Events.Sample");
    const auto name = osu_resource_path(song, resource, true);
    if (!name || name->find(':') != std::string::npos || !osu_line::is_writable_filename(*name))
        fail(osu_mania_write_diagnostic_code_t::invalid_resource,
             "sample event requires a safe relative audio resource without colons, commas or "
             "quotes",
             "Events.Sample");
    const auto time = osu_event_time(*row, "Events.Sample", lazer_profile, timestamp_at_row, fail);
    const auto line = "Sample," + time.text + "," + std::to_string(layer) + "," +
                      osu_line::quote_filename(*name) + "," + std::to_string(volume);
    output.push_back({time.value, *row, order, serial++, line});
    account_event();
}

template <typename timestamp_t, typename account_t, typename fail_t, typename warn_t>
void append_osu_bgm_events(
    std::vector<osu_output_event_t>& output, std::size_t& serial,
    const chart_document_t& chart, const measure_index_t& measures, const song_document_t& song,
    const retained_osu_event_fields_t& retained, bool lazer_profile, timestamp_t&& timestamp_at_row,
    account_t&& account_event, fail_t&& fail, warn_t&& warn) {
    for (const auto& measure : chart.measures) {
        for (const auto& event : measure.bgm_events) {
            if (event.end)
                warn(osu_mania_write_diagnostic_code_t::lossy_transform,
                     "osu! Sample event retains only the BGM head; hold tail is omitted",
                     "bgm_events[].end");
            if (event.sound) {
                const auto [layer, volume] = retained_sample_event_fields(retained, event.id.value);
                append_osu_sample_event(output, serial, measures, song, event.position,
                                        *event.sound, event.provenance.source_order, layer,
                                        volume, lazer_profile, timestamp_at_row, account_event,
                                        fail);
            }
            else
                warn(osu_mania_write_diagnostic_code_t::lossy_transform,
                     "empty background channel event has no osu! sample resource and was omitted",
                     "bgm_events");
        }
    }
}

auto is_osu_sound_event_projected(const chart_document_t& chart, const sound_channel_event_t& event,
                               resource_id_t resource) -> bool {
    return std::ranges::any_of(chart.measures, [&](const auto& measure) {
        return std::ranges::any_of(measure.notes, [&](const auto& note) {
            return note.position == event.position && note.end == event.end &&
                   note.lane == event.lane && note.sound == resource;
        });
    });
}

template <typename timestamp_t, typename account_t, typename fail_t>
void append_osu_sound_channels(
    std::vector<osu_output_event_t>& output, std::size_t& serial,
    const chart_document_t& chart, const measure_index_t& measures, const song_document_t& song,
    bool lazer_profile, timestamp_t&& timestamp_at_row, account_t&& account_event,
    fail_t&& fail) {
    for (const auto& channel : chart.sound_channels) {
        const auto asset = song.find_audio_asset(channel.source_clip.source);
        if (asset == nullptr)
            fail(osu_mania_write_diagnostic_code_t::invalid_resource,
                 "sound channel refers to an unknown audio asset", "sound_channels");
        const auto resource = std::ranges::find_if(song.resources, [&](const auto& item) {
            return item.asset == asset->id;
        });
        if (resource == song.resources.end())
            fail(osu_mania_write_diagnostic_code_t::invalid_resource,
                 "sound channel asset has no resource entry", "sound_channels");
        for (const auto& event : channel.events) {
            if (event.playable) {
                if (!is_osu_sound_event_projected(chart, event, resource->id))
                    fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                         "playable sound-channel event has no equivalent sampled hit object",
                         "sound_channels");
                continue;
            }
            if (event.continuation || event.end)
                fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                     "osu! Sample events cannot represent sustained sound-channel events",
                     "sound_channels");
            append_osu_sample_event(output, serial, measures, song, event.position, resource->id,
                                    event.provenance.source_order, 1, 100, lazer_profile,
                                    timestamp_at_row, account_event, fail);
        }
    }
}

template <typename timestamp_t, typename account_t, typename fail_t>
void append_osu_bga_events(std::vector<osu_output_event_t>& output, std::size_t& serial,
                           const chart_document_t& chart, const measure_index_t& measures,
                           const song_document_t& song,
                           const retained_osu_event_fields_t& retained, bool lazer_profile,
                           timestamp_t&& timestamp_at_row, account_t&& account_event,
                           fail_t&& fail) {
    for (const auto& event : chart.bga_events) {
        const auto row = measures.row_of(event.position);
        if (!row)
            fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                 "visual event lies outside chart geometry", "Events");
        if (event.kind != visual_event_kind_t::background &&
            event.kind != visual_event_kind_t::video)
            fail(osu_mania_write_diagnostic_code_t::unsupported_feature,
                 "osu! event export supports background images and videos only", "Events");
        const auto name = osu_resource_path(song, event.resource, false);
        if (!name || !osu_line::is_writable_filename(*name))
            fail(osu_mania_write_diagnostic_code_t::invalid_resource,
                 "visual event refers to an unsafe or missing visual asset, or its path contains a "
                 "comma or quote",
                 "Events");
        const auto time = osu_event_time(*row, "Events", lazer_profile, timestamp_at_row, fail);
        const auto line = (event.kind == visual_event_kind_t::video ? "Video," : "0,") +
                          time.text + "," + osu_line::quote_filename(*name) + "," +
                          retained_event_offsets(retained, event.id.value);
        output.push_back({time.value, *row, event.provenance.source_order, serial++, line});
        account_event();
    }
}

template <typename timestamp_t, typename account_t, typename fail_t, typename warn_t>
auto serialize_osu_bookmarks(const chart_document_t& chart, const measure_index_t& measures,
                             timestamp_t&& timestamp_at_row, account_t&& account_event,
                             fail_t&& fail, warn_t&& warn) -> std::vector<std::int64_t> {
    std::vector<std::int64_t> times;
    times.reserve(chart.bookmarks.size());
    for (const auto& bookmark : chart.bookmarks) {
        std::int64_t milliseconds{};
        if (bookmark.anchor == marker_anchor_t::audio_time) {
            if (!bookmark.audio_milliseconds)
                fail(osu_mania_write_diagnostic_code_t::invalid_document,
                     "audio-time bookmark is missing its millisecond value", "Editor.Bookmarks");
            milliseconds = *bookmark.audio_milliseconds;
        } else {
            if (!bookmark.position)
                fail(osu_mania_write_diagnostic_code_t::invalid_document,
                     "beat bookmark is missing its chart position", "Editor.Bookmarks");
            const auto row = measures.row_of(*bookmark.position);
            if (!row)
                fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                     "bookmark lies outside chart geometry", "Editor.Bookmarks");
            const auto rounded = writer_round_ms(timestamp_at_row(*row));
            if (!rounded)
                fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                     "bookmark time is outside the integer millisecond range", "Editor.Bookmarks");
            milliseconds = *rounded;
        }
        if (!bookmark.label.empty())
            warn(osu_mania_write_diagnostic_code_t::lossy_transform,
                 "bookmark label was omitted because osu! stores bookmark times only",
                 "Editor.Bookmarks");
        account_event();
        times.push_back(milliseconds);
    }
    std::ranges::sort(times);
    return times;
}

auto write_osu_chart(const song_document_t& song, osu_mania_write_options_t options)
    -> osu_mania_write_outcome_t {
    osu_mania_write_outcome_t result{};
    const auto fail = [&](osu_mania_write_diagnostic_code_t code, std::string message,
                          std::string field = {}) -> void {
        format_detail::throw_format_failure(osu_mania_write_diagnostic_t{
            .code = code, .message = std::move(message), .location = std::move(field)});
    };
    const auto warn = [&](osu_mania_write_diagnostic_code_t code, std::string message,
                          std::string field = {}) {
        result.diagnostics.push_back({.severity = diagnostic_severity_t::warning,
                                      .code = code,
                                      .message = std::move(message),
                                      .location = std::move(field)});
    };
    try {
        const auto* chart = select_osu_chart(song, options, fail);
        const auto output_profile = select_osu_profile(song, *chart, options, fail);
        const bool lazer_profile = output_profile == osu_mania_file_profile_t::lazer_v128;

        auto baked_chart = validate_and_bake_osu_chart(song, *chart, fail);
        chart = &*baked_chart.value;
        auto storyboard_output = prepare_osu_storyboard(song, options, fail);
        validate_osu_chart_features(*chart, options, fail, warn);
        auto geometry = build_osu_export_geometry(*chart, options, fail);
        const auto& measures = geometry.measures;
        const auto& ordered_lane_ids = geometry.ordered_lane_ids;
        const auto keys = ordered_lane_ids.size();
        const auto lane_column = [&](lane_id_t lane) -> std::optional<std::size_t> {
            const auto found = std::ranges::find(ordered_lane_ids, lane);
            if (found == ordered_lane_ids.end())
                return std::nullopt;
            return static_cast<std::size_t>(std::distance(ordered_lane_ids.begin(), found));
        };

        const auto bpm_timing = build_osu_bpm_timing(*chart, measures, fail);
        const auto& bpms = bpm_timing.events;
        const auto relative_milliseconds_at = [&](std::uint64_t row) {
            return osu_relative_milliseconds(bpm_timing, row,
                                             chart->divisions_per_standard_measure, fail);
        };

        const auto retained_note_times = retained_osu_note_times(*chart);
        auto offset_seconds = rational_value(chart->beat_zero_audio_offset_seconds);
        if (!offset_seconds)
            fail(osu_mania_write_diagnostic_code_t::invalid_document,
                 "beat-zero audio offset is invalid", "beat_zero_audio_offset_seconds");
        auto offset_ms = *offset_seconds * 1000.0L;
        if (const auto inferred = infer_osu_offset_ms(*chart, measures, bpms, retained_note_times,
                                                      relative_milliseconds_at))
            offset_ms = *inferred;
        const auto timestamp_at_row = [&](std::uint64_t row) {
            return offset_ms + relative_milliseconds_at(row);
        };

        const auto scrolls = collect_osu_scroll_events(*chart, measures, fail);
        const auto kiais = collect_osu_kiai_events(*chart, measures, fail);
        std::size_t event_count{};
        const auto account_event = [&]() {
            if (event_count >= options.max_events)
                fail(osu_mania_write_diagnostic_code_t::output_limit,
                     "osu! event count exceeds the configured export bound", "events");
            ++event_count;
        };
        std::size_t event_serial{};
        auto timing_output = build_osu_timing_output(
            *chart, measures, bpm_timing, scrolls, kiais, timestamp_at_row, account_event,
            event_serial, fail);

        const auto row_volumes = osu_row_volumes_t::from(*chart);
        std::vector<osu_output_event_t> hit_output;
        bool rounded_hit_time{};
        std::size_t note_serial{};
        for (std::size_t measure_index = 0; measure_index < chart->measures.size();
             ++measure_index) {
            const auto& measure = chart->measures[measure_index];
            for (const auto& note : measure.notes) {
                const auto lane = lane_column(note.lane);
                if (!lane)
                    fail(osu_mania_write_diagnostic_code_t::invalid_layout,
                         "note refers to a lane outside the osu!mania layout", "HitObjects.lane");
                const auto begin_row = measures.row_of(note.position);
                if (!begin_row)
                    fail(osu_mania_write_diagnostic_code_t::unrepresentable_position,
                         "note head lies outside chart geometry", "HitObjects.time");
                hit_output.push_back(serialize_osu_note(
                    note, *begin_row, chart->divisions_per_standard_measure, *lane, keys, song,
                    row_volumes, measures, retained_note_times,
                    lazer_profile, rounded_hit_time, timestamp_at_row, note_serial, account_event,
                    fail, warn));
                ++note_serial;
            }
        }
        std::ranges::stable_sort(hit_output, [](const auto& left, const auto& right) {
            return std::tuple{left.milliseconds, left.row, left.order, left.serial} <
                   std::tuple{right.milliseconds, right.row, right.order, right.serial};
        });
        if (rounded_hit_time && !lazer_profile)
            warn(osu_mania_write_diagnostic_code_t::timestamp_quantization,
                 "fractional hit-object milliseconds were rounded to nearest integer; exact "
                 "half-millisecond ties round away from zero",
                 "HitObjects.time");

        std::vector<osu_output_event_t> event_output;
        const auto retained_events = retained_osu_event_fields(*chart);
        append_osu_bgm_events(event_output, event_serial, *chart, measures, song, retained_events,
                              lazer_profile, timestamp_at_row, account_event, fail, warn);
        append_osu_sound_channels(event_output, event_serial, *chart, measures, song,
                                  lazer_profile, timestamp_at_row, account_event, fail);
        append_osu_bga_events(event_output, event_serial, *chart, measures, song,
                              retained_events, lazer_profile, timestamp_at_row, account_event,
                              fail);
        auto bookmark_times = serialize_osu_bookmarks(*chart, measures, timestamp_at_row,
                                                      account_event, fail, warn);

        auto music_files = collect_osu_music_files(song, *chart, fail);
        auto tags = collect_osu_tags(song, *chart, fail);
        auto extra_fields = options.preserve_unknown_fields
                                ? passthrough_fields(*chart, song, result.diagnostics)
                                : std::vector<passthrough_field_t>{};
        project_osu_specialstyle_field(*chart, extra_fields);
        project_osu_preview_field(song, *chart, extra_fields, result.diagnostics);
        if (!result.ok())
            return result;
        std::size_t metadata_field_count{};
        std::size_t metadata_bytes{};
        const auto account_metadata = [&](std::string_view line) {
            if (metadata_field_count >= options.max_metadata_fields ||
                line.size() > options.max_metadata_bytes ||
                metadata_bytes > options.max_metadata_bytes - line.size()) {
                fail(osu_mania_write_diagnostic_code_t::metadata_limit,
                     "osu! metadata exceeds the configured field-count or byte limit", "metadata");
            }
            ++metadata_field_count;
            metadata_bytes += line.size();
        };
        account_osu_metadata(music_files, bookmark_times, song, *chart, tags, keys, extra_fields,
                             account_metadata);
        result.value = assemble_osu_output(song, *chart, options, output_profile, music_files,
                                          bookmark_times, tags, keys, extra_fields, event_output,
                                          timing_output, hit_output, storyboard_output,
                                          account_event, fail);
    } catch (const format_detail::format_failure_t<osu_mania_write_diagnostic_t>& failure) {
        result.value.reset();
        result.diagnostics.push_back(failure.diagnostic);
    } catch (const std::exception& error) {
        result.value.reset();
        result.diagnostics.push_back(
            {.severity = diagnostic_severity_t::error,
             .code = osu_mania_write_diagnostic_code_t::invalid_document,
             .message = std::string("osu! export failed atomically: ") + error.what(),
             .location = "document"});
    } catch (...) {
        result.value.reset();
        result.diagnostics.push_back({.severity = diagnostic_severity_t::error,
                                      .code = osu_mania_write_diagnostic_code_t::invalid_document,
                                      .message = "osu! export failed atomically",
                                      .location = "document"});
    }
    return result;
}

} // namespace
} // namespace osu_mania_detail

auto write_osu_mania(const song_document_t& song, osu_mania_write_options_t options)
    -> osu_mania_write_outcome_t {
    return osu_mania_detail::write_osu_chart(song, std::move(options));
}

auto osu_sample_context_index_t::from(const chart_document_t& chart)
    -> std::optional<osu_sample_context_index_t> {
    auto measures = measure_index_t::from(chart);
    if (!measures) return {};
    osu_sample_context_index_t result{.measures = std::move(*measures)};
    for (const auto& group : chart.metadata.format_groups)
        for (const auto& [key, value] : group.ordered_fields)
            if (key == "General.SampleSet") {
                if (value == "Soft") result.initial.normal_set = osu_sample_set_t::soft;
                if (value == "Drum") result.initial.normal_set = osu_sample_set_t::drum;
            }
    const auto consider = [&](local_position_t at, const source_provenance_t& source) {
        const auto row = result.measures.row_of(at);
        if (!row || source.family != format_family_t::osu_mania ||
            source.source_spelling.empty()) return;
        const auto fields = osu_mania_detail::osu_timing_sample_fields(source);
        result.entries.push_back({.row = *row, .source_order = source.source_order,
            .custom_index = std::max<std::int64_t>(fields[1], 0)});
    };
    for (const auto& event : chart.bpms) consider(event.position, event.provenance);
    for (const auto& event : chart.scrolls) consider(event.position, event.provenance);
    std::ranges::stable_sort(result.entries, [](const entry_t& a, const entry_t& b) {
        return std::tie(a.row, a.source_order) < std::tie(b.row, b.source_order);
    });
    const auto collect = [&](const auto& events, auto& values) {
        for (const auto& event : events)
            if (const auto row = result.measures.row_of(event.position)) values.emplace_back(*row, event.value);
        std::ranges::sort(values);
    };
    collect(chart.volumes, result.volumes);
    collect(chart.sample_sets, result.sample_sets);
    return result;
}

auto osu_skin_sample_asset_t::export_filename() const -> std::string {
    return sample.stem() + text_util::ascii_lowercase(source_path.extension().generic_string());
}

auto build_osu_skin_sample_assets(const song_document_t& song) -> std::vector<osu_skin_sample_asset_t> {
    std::vector<osu_skin_sample_asset_t> result;
    for (const auto& asset : song.audio_assets) {
        const auto sample = osu_skin_sample_t::from(asset.source_path.filename());
        if (!sample) continue;
        bool used{};
        bool missing{true};
        for (const auto& resource : song.resources) {
            if (resource.asset != asset.id) continue;
            used = true;
            missing = missing && resource.missing;
        }
        if (used)
            result.push_back({.asset = asset.id, .source_path = asset.source_path, .sample = *sample, .missing = missing});
    }
    return result;
}

auto osu_sample_context_index_t::fields_at(local_position_t position) const -> std::array<std::int64_t, 3> {
    const auto row = measures.row_of(position);
    if (!row) return {0, 0, 100};
    const auto next = std::ranges::upper_bound(entries, *row, {}, &entry_t::row);
    const auto index = next == entries.begin() ? 0 : std::prev(next)->custom_index;
    const auto held = [&](const auto& values, std::int64_t fallback) {
        const auto after = std::ranges::upper_bound(values, *row, {}, &sample_control_t::row);
        return after == values.begin() ? fallback : std::prev(after)->value;
    };
    return {held(sample_sets, 0), index, held(volumes, 100)};
}

auto osu_sample_context_index_t::at(local_position_t position) const -> osu_sample_context_t {
    const auto fields = fields_at(position);
    // A timing point's index 0 asks osu! for skin samples; before any timing point the map's apply.
    const auto row = measures.row_of(position);
    const bool timed = row && std::ranges::upper_bound(entries, *row, {}, &entry_t::row) != entries.begin();
    return {.normal_set = fields[0] == 0 ? initial.normal_set : static_cast<osu_sample_set_t>(fields[0]),
        .custom_index = timed ? fields[1] : std::max<std::int64_t>(1, fields[1]), .volume = fields[2]};
}

namespace {
using sample_source_rows_t = std::map<std::pair<measure_id_t, std::uint64_t>, const source_provenance_t*>;
template<class Event>
void collect_sample_source_rows(const std::vector<Event>& events, sample_source_rows_t& sources) {
    for (const auto& event : events) {
        if (event.provenance.family != format_family_t::osu_mania || event.provenance.source_spelling.empty()) continue;
        auto& source = sources[{event.position.measure, event.position.row}];
        if (!source || source->source_order <= event.provenance.source_order) source = &event.provenance;
    }
}
}
auto materialize_osu_sample_controls(chart_document_t& chart) -> bool {
    if (!chart.volumes.empty() || !chart.sample_sets.empty()) return true;
    sample_source_rows_t sources;
    collect_sample_source_rows(chart.bpms, sources);
    collect_sample_source_rows(chart.scrolls, sources);
    if (sources.empty()) return true;
    const auto ceiling = next_chart_object_id(chart);
    if (!ceiling.id || sources.size() > (UINT64_MAX - ceiling.id->value) / 2) return false;
    auto id = ceiling.id->value;
    chart.volumes.reserve(sources.size());
    chart.sample_sets.reserve(sources.size());
    for (const auto& [at, source] : sources) {
        const local_position_t position{at.first, at.second};
        const auto fields = osu_mania_detail::osu_timing_sample_fields(*source);
        chart.volumes.push_back({.id = {id++}, .position = position,
            .value = std::clamp<std::int64_t>(fields[2], 0, 100), .provenance = {.family = format_family_t::osu_mania, .source_order = source->source_order}});
        chart.sample_sets.push_back({.id = {id++}, .position = position,
            .value = fields[0] >= 0 && fields[0] <= 3 ? fields[0] : 0, .provenance = {.family = format_family_t::osu_mania, .source_order = source->source_order}});
    }
    return true;
}

} // namespace wormedit
