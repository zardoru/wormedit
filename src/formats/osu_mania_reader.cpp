#include "osu_mania_timing.h"
#include <wormedit/core/storyboard.h>

namespace wormedit {
namespace osu_mania_detail {
namespace {

auto find_osu_value(const std::vector<field_t>& fields, std::string_view section,
                    std::string_view key) -> std::optional<std::string_view> {
    for (auto found = fields.rbegin(); found != fields.rend(); ++found)
        if (found->section == section && found->key == key) return found->value;
    return std::nullopt;
}

template <typename fail_t>
auto validate_osu_mania_keys(const std::vector<field_t>& fields, fail_t&& fail) -> std::int64_t {
    const auto mode_text = find_osu_value(fields, "General", "Mode");
    std::int64_t mode{};
    if (!mode_text || !parse_integer(*mode_text, mode) || mode != 3)
        fail(osu_mania_parse_diagnostic_code_t::unsupported_mode,
             "only osu! mode 3 (mania) is supported");
    const auto keys_text = find_osu_value(fields, "Difficulty", "CircleSize");
    std::int64_t keys{};
    if (!keys_text || !parse_integer(*keys_text, keys) || keys < minimum_osu_mania_keys || keys > maximum_osu_mania_keys)
        fail(osu_mania_parse_diagnostic_code_t::invalid_difficulty,
             "CircleSize must be an integer key count from 1 through 18");
    return keys;
}

auto make_source_group(const std::shared_ptr<const std::vector<std::byte>>& bytes,
                       const std::vector<field_t>& fields,
                       const std::vector<source_line_t>& events,
                       const std::vector<source_line_t>& timing,
                       const std::vector<source_line_t>& hits) -> format_metadata_t {
    format_metadata_t group;
    group.family = format_family_t::osu_mania;
    group.encoding.detected = text_encoding_t::utf8;
    group.encoding.original_bytes = bytes;
    group.encoding.unchanged_since_import = true;
    std::vector<retained_source_entry_t> retained;
    retained.reserve(fields.size() + events.size() + timing.size() + hits.size());
    for (const auto& field : fields)
        retained.push_back({field.order, field.section + "." + field.key, field.value});
    const auto append_lines = [&](const std::vector<source_line_t>& lines, std::string_view key) {
        for (const auto& line : lines)
            retained.push_back({line.order, std::string(key), std::string(line.text)});
    };
    append_lines(events, "Events[]");
    append_lines(timing, "TimingPoints[]");
    append_lines(hits, "HitObjects[]");
    std::ranges::stable_sort(retained, {}, &retained_source_entry_t::order);
    for (auto& entry : retained) {
        group.ordered_fields.emplace_back(std::move(entry.key), std::move(entry.value));
        group.ordered_field_source_orders.push_back(entry.order);
    }
    return group;
}

void retain_osu_source_value(format_metadata_t& group, std::string key, std::string value,
                             std::size_t order, bool has_identity = true) {
    group.ordered_fields.emplace_back(std::move(key), std::move(value));
    if (has_identity) group.ordered_field_source_orders.push_back(order);
}

template <typename object_id_t>
void append_osu_layout(chart_document_t& chart, std::int64_t keys, bool special_style,
                       object_id_t&& take_object_id) {
    lane_layout_t layout;
    layout.profile_id = "osu-mania-" + std::to_string(keys) + "k";
    layout.display_name = std::to_string(keys) + "K";
    layout.lanes.reserve(static_cast<std::size_t>(keys));
    for (std::int64_t column = 0; column < keys; ++column)
        layout.lanes.push_back({.id = lane_id_t{static_cast<std::uint64_t>(column + 1)},
                                .name = "Key " + std::to_string(column + 1),
                                .role = lane_role_t::playable,
                                .display_order = static_cast<std::uint32_t>(column)});
    assign_lane_key_colors(layout);
    if (special_style && has_osu_special_style(static_cast<std::size_t>(keys))) {
        auto profile = make_osu_mania_profile(static_cast<std::uint32_t>(keys), true);
        layout = std::move(profile->layout);
        chart.input_profile = std::move(profile->input);
    } else if (const auto input = make_default_input_profile_for(layout)) {
        chart.input_profile = *input;
    }
    chart.lane_layouts.push_back({.id = take_object_id(0),
                                  .position = {chart.measures.front().id, 0},
                                  .layout = std::move(layout)});
}

void populate_osu_metadata(song_document_t& song, chart_document_t& chart,
                           const std::vector<field_t>& fields,
                           std::optional<storyboard_document_model_t> storyboard,
                           const format_metadata_t& source_group) {
    const auto value = [&](std::string_view section, std::string_view key) {
        const auto found = find_osu_value(fields, section, key);
        return found ? std::string(*found) : std::string{};
    };
    song.metadata.title = value("Metadata", "Title");
    if (song.metadata.title.empty()) song.metadata.title = value("Metadata", "TitleUnicode");
    song.metadata.artist = value("Metadata", "Artist");
    if (song.metadata.artist.empty()) song.metadata.artist = value("Metadata", "ArtistUnicode");
    if (const auto tags = find_osu_value(fields, "Metadata", "Tags")) {
        std::string_view remaining = *tags;
        while (!remaining.empty()) {
            remaining = trim(remaining);
            if (remaining.empty()) break;
            const auto end = remaining.find_first_of(" \t");
            song.metadata.ordered_search_tags.emplace_back(remaining.substr(0, end));
            if (end == std::string_view::npos) break;
            remaining.remove_prefix(end);
        }
    }
    chart.metadata.name = value("Metadata", "Version");
    chart.metadata.author = value("Metadata", "Creator");
    if (storyboard) {
        auto name = chart.metadata.name.empty() ? "osu!mania storyboard" : chart.metadata.name;
        song.storyboards.push_back({.id = storyboard_id_t{1}, .name = std::move(name),
                                    .model = std::move(storyboard)});
    }
    chart.metadata.format_groups.push_back(source_group);
    song.metadata.format_groups.push_back(source_group);
}

template <typename resource_catalog_t>
auto resolve_hit_samples(const std::vector<hit_object_t>& objects,
                         resource_catalog_t& resources) -> std::vector<std::optional<resource_id_t>> {
    std::vector<std::optional<resource_id_t>> result;
    result.reserve(objects.size());
    for (const auto& object : objects) {
        std::optional<resource_id_t> sound;
        if (!object.hit_sample.empty()) {
            const auto parts = split(object.hit_sample, ':');
            const auto index = object.end_time ? std::size_t{5} : std::size_t{4};
            if (parts.size() > index && !parts[index].empty())
                sound = resources.add_audio(parts[index], resource_role_t::sample,
                                            "HitObjects.hitSample", object.order);
        }
        result.push_back(sound);
    }
    return result;
}

template <typename resource_catalog_t>
auto resolve_visual_resources(const std::vector<pending_visual_t>& visuals,
                              resource_catalog_t& resources)
    -> std::vector<std::optional<resource_id_t>> {
    std::vector<std::optional<resource_id_t>> result;
    result.reserve(visuals.size());
    for (const auto& visual : visuals)
        result.push_back(resources.add_visual(visual.path, visual.kind, resource_role_t::bga,
                                              "Events", visual.order));
    return result;
}

template <typename object_id_t, typename fail_t>
void append_osu_bookmarks(chart_document_t& chart,
                          std::optional<std::string_view> bookmark_text,
                          object_id_t&& take_object_id, fail_t&& fail) {
    if (!bookmark_text) return;
    for (const auto value : split(*bookmark_text, ',')) {
        std::int64_t milliseconds{};
        if (!parse_integer(value, milliseconds))
            fail(osu_mania_parse_diagnostic_code_t::malformed_field,
                 "Editor Bookmarks must be a comma-separated list of integer milliseconds");
        chart.bookmarks.push_back({.id = take_object_id(0), .label = {},
                                   .anchor = marker_anchor_t::audio_time,
                                   .audio_milliseconds = milliseconds});
    }
}

template <typename fail_t>
auto decode_osu_source(std::span<const std::byte> bytes,
                       const osu_mania_parse_options_t& options, std::string& source,
                       fail_t&& fail) -> std::size_t {
    if (bytes.size() > options.max_source_bytes)
        fail(osu_mania_parse_diagnostic_code_t::source_limit,
             "osu! source exceeds the configured byte limit");
    source.reserve(bytes.size());
    for (const auto byte : bytes)
        source.push_back(static_cast<char>(std::to_integer<unsigned char>(byte)));
    std::string_view text(source);
    std::size_t bom_size{};
    if (text.starts_with("\xef\xbb\xbf")) {
        text.remove_prefix(3);
        bom_size = 3;
    }
    if (const auto bad = valid_utf8(text))
        fail(osu_mania_parse_diagnostic_code_t::invalid_encoding,
             "osu! source must be valid UTF-8", 0, *bad + bom_size);
    return bom_size;
}

template <typename fail_t>
void account_metadata(metadata_budget_t& budget, std::size_t bytes, std::size_t order,
                      std::size_t offset, const osu_mania_parse_options_t& options,
                      fail_t&& fail) {
    if (budget.count >= options.max_metadata_fields || bytes > options.max_metadata_bytes ||
        budget.bytes > options.max_metadata_bytes - bytes)
        fail(osu_mania_parse_diagnostic_code_t::metadata_limit,
             "osu! metadata exceeds the configured field-count or byte limit", order, offset);
    ++budget.count;
    budget.bytes += bytes;
}

template <typename fail_t>
void partition_osu_line(const source_line_t& line, osu_section_lines_t& result,
                        metadata_budget_t& budget, const osu_mania_parse_options_t& options,
                        fail_t&& fail) {
    if (line.section == "Events") { result.events.push_back(line); return; }
    if (line.section == "TimingPoints") { result.timing.push_back(line); return; }
    if (line.section == "HitObjects") { result.hit_objects.push_back(line); return; }
    const auto colon = line.text.find(':');
    if (colon == std::string_view::npos) {
        if (line.section == "General" || line.section == "Editor" ||
            line.section == "Metadata" || line.section == "Difficulty" ||
            line.section == "Colours")
            fail(osu_mania_parse_diagnostic_code_t::malformed_field,
                 "known osu! key/value sections require a colon-delimited field", line.order,
                 line.byte_offset);
        account_metadata(budget, line.text.size(), line.order, line.byte_offset, options, fail);
        result.fields.push_back({line.section, "[]", std::string(line.text),
                                 std::string(line.text), line.order});
        return;
    }
    account_metadata(budget, line.text.size(), line.order, line.byte_offset, options, fail);
    result.fields.push_back({line.section, std::string(trim(line.text.substr(0, colon))),
                             std::string(trim(line.text.substr(colon + 1))),
                             std::string(line.text), line.order});
}

template <typename fail_t>
auto partition_osu_sections(const std::vector<source_line_t>& lines,
                            const osu_mania_parse_options_t& options, fail_t&& fail)
    -> osu_section_lines_t {
    osu_section_lines_t result;
    metadata_budget_t budget;
    for (const auto& line : lines) partition_osu_line(line, result, budget, options, fail);
    return result;
}

template <typename fail_t>
void consume_source_line(std::string_view trimmed, std::string_view raw_line,
                         std::string& current_section, std::size_t order,
                         std::size_t byte_offset, const osu_mania_parse_options_t& options,
                         source_scan_result_t& result, fail_t&& fail) {
    if (!result.format_version) {
        constexpr std::string_view prefix = "osu file format v";
        if (!trimmed.starts_with(prefix))
            fail(osu_mania_parse_diagnostic_code_t::malformed_field,
                 "the first osu! content line must declare its file format version", order,
                 byte_offset);
        const auto version_text = trim(trimmed.substr(prefix.size()));
        std::uint32_t version{};
        if (!parse_integer(version_text, version))
            fail(osu_mania_parse_diagnostic_code_t::malformed_field,
                 "osu! file format version must be an unsigned integer", order,
                 byte_offset + prefix.size());
        if (!is_supported_osu_version(version))
            fail(osu_mania_parse_diagnostic_code_t::unsupported_version,
                 "only stable v5 to v14 and lazer v128 osu! file formats are supported", order,
                 byte_offset + prefix.size());
        result.format_version = version;
        result.fields.push_back({"osu", "file_format", std::string(version_text),
                                 std::string(trimmed), order});
    } else if (trimmed.front() == '[' && trimmed.back() == ']') {
        if (trimmed.size() <= 2)
            fail(osu_mania_parse_diagnostic_code_t::invalid_section,
                 "section name cannot be empty", order, byte_offset);
        current_section = std::string(trim(trimmed.substr(1, trimmed.size() - 2)));
    } else if (current_section.empty() && trimmed.starts_with("osu file format v")) {
        fail(osu_mania_parse_diagnostic_code_t::malformed_field,
             "osu! source declares its file format version more than once", order, byte_offset);
    } else {
        result.lines.push_back({trimmed, raw_line, current_section, order, byte_offset});
        if (result.lines.size() > options.max_lines)
            fail(osu_mania_parse_diagnostic_code_t::source_limit,
                 "osu! source exceeds the configured line limit", order, byte_offset);
    }
}

template <typename fail_t>
auto scan_source_lines(std::string_view text, std::size_t bom_size,
                       const osu_mania_parse_options_t& options, fail_t&& fail)
    -> source_scan_result_t {
    source_scan_result_t result;
    std::string current_section;
    std::size_t offset{};
    std::size_t order{};
    while (offset < text.size()) {
        const auto newline = text.find('\n', offset);
        auto line = text.substr(offset, newline == std::string_view::npos
                                           ? text.size() - offset : newline - offset);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const auto trimmed = trim(line);
        if (!trimmed.empty() && !trimmed.starts_with("//")) {
            consume_source_line(trimmed, line, current_section, order, offset + bom_size,
                                options, result, fail);
            ++order;
        }
        if (newline == std::string_view::npos) break;
        offset = newline + 1;
    }
    if (!result.format_version)
        fail(osu_mania_parse_diagnostic_code_t::malformed_field,
             "osu! source is missing its file format version header");
    return result;
}

template <typename fail_t>
auto parse_timing_points(const std::vector<source_line_t>& lines, fail_t&& fail)
    -> std::vector<timing_point_t> {
    std::vector<timing_point_t> result;
    result.reserve(lines.size());
    for (const auto& line : lines) {
        const auto parts = split(line.text, ',');
        timing_point_t point;
        std::int64_t uninherited{};
        std::uint64_t effects{};
        if (parts.size() < 8 || !parse_number(parts[0], point.time) ||
            !parse_number(parts[1], point.beat_length) || !parse_integer(parts[2], point.meter) ||
            !parse_integer(parts[3], point.sample_set) ||
            !parse_integer(parts[4], point.sample_index) || !parse_integer(parts[5], point.volume) ||
            !parse_integer(parts[6], uninherited) || !parse_integer(parts[7], effects) ||
            (uninherited != 0 && uninherited != 1) || point.meter < 1 || point.meter > 32 ||
            point.beat_length == 0.0L ||
            (uninherited == 0 && point.beat_length > 0.0L) || effects > UINT32_MAX) {
            fail(osu_mania_parse_diagnostic_code_t::invalid_timing_point,
                 "invalid osu! timing point; expected finite time, nonzero beat length, meter, "
                 "and flags",
                 line.order, line.byte_offset);
        }
        point.uninherited = uninherited == 1;
        point.reversed = point.uninherited && point.beat_length < 0.0L;
        if (point.reversed) point.beat_length = -point.beat_length;
        point.effects = static_cast<std::uint32_t>(effects);
        point.order = line.order;
        point.raw_line = std::string(line.text);
        result.push_back(std::move(point));
    }
    return result;
}

auto parse_osu_object_time(std::string_view text, std::uint32_t version, long double& value)
    -> bool {
    if (!is_stable_osu_version(version)) return parse_number(text, value);
    std::int64_t integer{};
    if (!parse_integer(text, integer)) return false;
    value = static_cast<long double>(integer);
    return true;
}

template <typename fail_t>
void parse_hold_fields(const std::vector<std::string>& parts, hit_object_t& object,
                       std::uint32_t version, const source_line_t& line, fail_t&& fail) {
    if (parts.size() < 6)
        fail(osu_mania_parse_diagnostic_code_t::invalid_hit_object,
             "hold object is missing its end-time/sample field", line.order, line.byte_offset);
    const auto hold_parts = split(parts[5], ':');
    long double end_time{};
    if (hold_parts.empty() || !parse_osu_object_time(hold_parts.front(), version, end_time) ||
        end_time < object.time || end_time > 604'800'000.0L)
        fail(osu_mania_parse_diagnostic_code_t::invalid_hit_object,
             is_stable_osu_version(version)
                 ? "hold end time must be an integer at or after its head"
                 : "hold end time must be a finite decimal at or after its head",
             line.order, line.byte_offset);
    object.end_time = end_time;
    object.end_time_spelling = std::string(hold_parts.front());
    object.hit_sample = parts[5];
}

template <typename fail_t>
auto parse_hit_object_line(const source_line_t& line, std::uint32_t version, fail_t&& fail)
    -> hit_object_t {
    const auto parts = osu_line::split_fields(line.text);
    hit_object_t object;
    if (parts.size() < 5 || !parse_integer(parts[0], object.x) ||
        !parse_osu_object_time(parts[2], version, object.time) ||
        !parse_integer(parts[3], object.type) || !parse_integer(parts[4], object.hit_sound) ||
        object.x < 0 || object.x > 512 || object.time < -86'400'000.0L ||
        object.time > 604'800'000.0L || object.type == 0)
        fail(osu_mania_parse_diagnostic_code_t::invalid_hit_object,
             "malformed osu! hit object or out-of-range lane/time", line.order, line.byte_offset);
    object.time_spelling = parts[2];
    const bool hold = (object.type & 128U) != 0;
    const bool circle = (object.type & 1U) != 0;
    if ((!hold && !circle) || (object.type & (2U | 8U)) != 0)
        fail(osu_mania_parse_diagnostic_code_t::invalid_hit_object,
             "osu!mania supports tap and hold objects; sliders and spinners are not supported",
             line.order, line.byte_offset);
    if (hold) parse_hold_fields(parts, object, version, line, fail);
    else if (parts.size() >= 6) object.hit_sample = parts[5];
    object.order = line.order;
    object.raw_line = std::string(line.text);
    return object;
}

auto event_offsets(const std::vector<std::string>& parts) -> std::string {
    return parts.size() >= 5 ? parts[3] + "," + parts[4] : std::string{};
}

auto sample_event_fields(const std::vector<std::string>& parts) -> std::string {
    return parts[2] + "," + (parts.size() >= 5 ? parts[4] : std::string{"100"});
}

template <typename fail_t>
auto parse_event_line(const source_line_t& line, fail_t&& fail)
    -> parsed_event_lines_t {
    parsed_event_lines_t result;
    const auto parts = osu_line::split_fields(line.text);
    const auto& kind = parts.front();
    const auto indentation = line.raw_text.find_first_not_of(" \t");
    const bool indented = indentation != std::string_view::npos && indentation != 0;
    const bool background = kind == "0" || kind == "Background";
    const bool video = kind == "Video" || kind == "1";
    if (!indented && (background || video) && parts.size() >= 3) {
        long double event_time{};
        if (!parse_number(parts[1], event_time))
            fail(osu_mania_parse_diagnostic_code_t::malformed_field,
                 "background/video event time must be finite", line.order, line.byte_offset);
        result.visuals.push_back(
            {event_time, osu_line::clean_filename(parts[2]), video ? asset_kind_t::video : asset_kind_t::image,
             video ? visual_event_kind_t::video : visual_event_kind_t::background, line.order,
             event_offsets(parts)});
    } else if (!indented && (kind == "Sprite" || kind == "Animation") && parts.size() >= 4) {
        result.resources.push_back({.path = osu_line::clean_filename(parts[3]), .kind = asset_kind_t::image,
                                    .role = resource_role_t::bga, .order = line.order,
                                    .time = std::nullopt, .sample_event = false});
        result.storyboard_lines.push_back(line);
    } else if (!indented && kind == "Sample" && parts.size() >= 4) {
        long double sample_time{};
        if (!parse_number(parts[1], sample_time))
            fail(osu_mania_parse_diagnostic_code_t::malformed_field,
                 "sample event time must be finite", line.order, line.byte_offset);
        result.resources.push_back(
            {osu_line::clean_filename(parts[3]), asset_kind_t::audio, resource_role_t::sample, line.order, sample_time,
             true, sample_event_fields(parts)});
    } else {
        result.storyboard_lines.push_back(line);
    }
    return result;
}

template <typename fail_t>
auto parse_event_lines(const std::vector<source_line_t>& lines, fail_t&& fail)
    -> parsed_event_lines_t {
    parsed_event_lines_t result;
    for (const auto& line : lines) {
        auto parsed = parse_event_line(line, fail);
        result.visuals.insert(result.visuals.end(), parsed.visuals.begin(), parsed.visuals.end());
        result.resources.insert(result.resources.end(), parsed.resources.begin(), parsed.resources.end());
        result.storyboard_lines.insert(result.storyboard_lines.end(), parsed.storyboard_lines.begin(),
                                       parsed.storyboard_lines.end());
    }
    return result;
}

template <typename fail_t>
void validate_storyboard_indentation(const std::vector<storyboard_node_t>& nodes,
                                     const std::vector<source_line_t>& lines,
                                     std::size_t expected_indent, fail_t&& fail) {
    for (const auto& node : nodes) {
        const auto& source_line = lines[static_cast<std::size_t>(node.source_order - 1)];
        const auto first_content = source_line.raw_text.find_first_not_of(" \t");
        const auto indentation = first_content == std::string_view::npos
                                     ? source_line.raw_text.size() : first_content;
        if (indentation != expected_indent)
            fail(osu_mania_parse_diagnostic_code_t::unsupported_storyboard,
                 "embedded storyboard uses a nested directive block that is not represented by "
                 "Sprite/loop nodes",
                 source_line.order, source_line.byte_offset);
        if (node.kind == storyboard_node_kind_t::loop)
            validate_storyboard_indentation(node.children, lines, expected_indent + 1, fail);
    }
}

template <typename order_map_t>
void remap_storyboard_nodes(std::vector<storyboard_node_t>& nodes, const order_map_t& source_order_for) {
    for (auto& node : nodes) {
        const auto order = source_order_for(node.source_order);
        node.source_order = order;
        node.command.source_order = order;
        remap_storyboard_nodes(node.children, source_order_for);
    }
}

auto count_storyboard_nodes(const std::vector<storyboard_node_t>& nodes) -> std::size_t {
    std::size_t count{};
    for (const auto& node : nodes) count += 1 + count_storyboard_nodes(node.children);
    return count;
}

template <typename fail_t, typename account_events_t>
auto parse_embedded_storyboard(const std::vector<source_line_t>& lines,
                               const osu_mania_parse_options_t& options,
                               fail_t&& fail, account_events_t&& account_events)
    -> std::optional<storyboard_document_model_t> {
    if (lines.empty()) return std::nullopt;
    std::string source;
    std::vector<std::size_t> orders;
    orders.reserve(lines.size());
    for (const auto& line : lines) {
        source.append(line.raw_text);
        source.push_back('\n');
        orders.push_back(line.order);
    }
    const auto node_limit = std::min<std::size_t>(options.max_events, 250'000);
    const auto line_limit = std::min<std::size_t>(options.max_lines, 250'000);
    auto parsed = parse_osb(source, {.maximum_input_bytes = options.max_source_bytes,
                                     .maximum_lines = line_limit,
                                     .maximum_nodes = node_limit});
    if (!parsed.value) {
        const auto index = parsed.diagnostics.empty() || parsed.diagnostics.front().line == 0
                               ? std::size_t{0}
                               : std::min(parsed.diagnostics.front().line - 1, orders.size() - 1);
        const auto bounded = !parsed.diagnostics.empty() &&
            (parsed.diagnostics.front().code == storyboard_diagnostic_code_t::input_too_large ||
             parsed.diagnostics.front().code == storyboard_diagnostic_code_t::line_limit ||
             parsed.diagnostics.front().code == storyboard_diagnostic_code_t::node_limit ||
             parsed.diagnostics.front().code == storyboard_diagnostic_code_t::nesting_limit ||
             parsed.diagnostics.front().code == storyboard_diagnostic_code_t::capacity_exceeded);
        const auto message = parsed.diagnostics.empty() ? "OSB parser failed without a diagnostic"
                                                        : parsed.diagnostics.front().message;
        fail(bounded ? osu_mania_parse_diagnostic_code_t::storyboard_limit
                     : osu_mania_parse_diagnostic_code_t::invalid_storyboard,
             "invalid embedded osu! storyboard: " + message, orders[index], lines[index].byte_offset);
    }
    const auto source_order_for = [&](std::uint64_t order) {
        return order == 0 || order > orders.size() ? std::size_t{}
                                                   : orders[static_cast<std::size_t>(order - 1)];
    };
    auto& model = *parsed.value;
    for (const auto& sprite : model.sprites)
        validate_storyboard_indentation(sprite.nodes, lines, 1, fail);
    for (auto& sprite : model.sprites) {
        const auto order = source_order_for(sprite.source_order);
        sprite.source_order = order;
        sprite.stable_id = static_cast<std::uint64_t>(order) + 1;
        remap_storyboard_nodes(sprite.nodes, source_order_for);
    }
    for (auto& line : model.retained_top_level_lines) line.source_order = source_order_for(line.source_order);
    std::size_t node_count{};
    for (const auto& sprite : model.sprites) node_count += count_storyboard_nodes(sprite.nodes);
    auto output_lines = model.sprites.size() + model.retained_top_level_lines.size();
    if (node_count > std::numeric_limits<std::size_t>::max() - output_lines)
        fail(osu_mania_parse_diagnostic_code_t::storyboard_limit,
             "embedded storyboard output line count overflowed");
    output_lines += node_count;
    if (output_lines > lines.size()) account_events(output_lines - lines.size());
    return std::move(model);
}

template <typename fail_t>
class osu_resource_catalog_t {
  public:
    osu_resource_catalog_t(song_document_t& source_song,
                           const osu_mania_parse_options_t& parse_options,
                           fail_t failure)
        : song(source_song), options(parse_options), fail(std::move(failure)) {}

    auto add_audio(std::string_view name, resource_role_t role, std::string source_field,
                   std::size_t source_order) -> std::optional<resource_id_t> {
        const auto path = relative_path_from_chart_text(name);
        if (!path)
            fail(osu_mania_parse_diagnostic_code_t::invalid_resource_path,
                 "osu! resource path must be a safe relative path", source_order);
        const auto key = path->generic_string();
        if (const auto found = audio_resources.find(key); found != audio_resources.end()) {
            add_audio_role(found->second, role);
            return found->second;
        }
        const auto asset = allocate_id<asset_id_t>(asset_ids);
        const auto resource = allocate_id<resource_id_t>(resource_ids);
        if (!asset || !resource)
            fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                 "resource ID space is exhausted", source_order);
        song.audio_assets.push_back({.id = *asset, .source_path = *path});
        song.resources.push_back({.id = *resource,
                                  .name = std::string(name),
                                  .asset = *asset,
                                  .roles = {role},
                                  .target_identities = {{format_family_t::osu_mania,
                                                         std::string(name), "audio-path"}},
                                  .missing = is_resource_missing(*path),
                                  .provenance = {format_family_t::osu_mania, "osu-mania",
                                                 std::move(source_field), std::string(name),
                                                 source_order}});
        audio_resources.emplace(key, *resource);
        return resource;
    }

    // osu! plays beatmap-folder files named like skin samples in place of the skin's,
    // so they become Sounds that later exports copy beside the chart.
    void add_skin_samples() {
        if (!options.asset_base_directory) return;
        constexpr std::size_t maximum_entries = 65'536;
        constexpr std::size_t maximum_samples = 1'024;
        std::vector<std::string> names;
        std::error_code error;
        std::size_t examined{};
        for (std::filesystem::directory_iterator entries{*options.asset_base_directory, error}, end;
             !error && entries != end && examined < maximum_entries; entries.increment(error), ++examined) {
            std::error_code status_error;
            if (!entries->is_regular_file(status_error) || status_error) continue;
            // A recognized name is plain ASCII, so it is a safe resource path.
            if (osu_skin_sample_t::from(entries->path().filename()))
                names.push_back(entries->path().filename().generic_string());
        }
        std::ranges::sort(names);
        if (names.size() > maximum_samples) names.resize(maximum_samples);
        for (const auto& name : names)
            add_audio(name, resource_role_t::sample, "osu.skin_sample", 0);
    }

    auto add_visual(std::string_view name, asset_kind_t kind, resource_role_t role,
                    std::string source_field, std::size_t source_order)
        -> std::optional<resource_id_t> {
        const auto path = relative_path_from_chart_text(name);
        if (!path)
            fail(osu_mania_parse_diagnostic_code_t::invalid_resource_path,
                 "osu! visual resource path must be a safe relative path", source_order);
        const auto key = path->generic_string();
        if (const auto found = visual_resources.find(key); found != visual_resources.end())
            return found->second;
        const auto asset = allocate_id<asset_id_t>(asset_ids);
        const auto resource = allocate_id<resource_id_t>(resource_ids);
        if (!asset || !resource)
            fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                 "resource ID space is exhausted", source_order);
        song.visual_assets.push_back({.id = *asset, .kind = kind, .source_path = *path});
        song.resources.push_back({.id = *resource,
                                  .name = std::string(name),
                                  .asset = *asset,
                                  .roles = {role},
                                  .target_identities = {{format_family_t::osu_mania,
                                                         std::string(name), "visual-path"}},
                                  .missing = is_resource_missing(*path),
                                  .provenance = {format_family_t::osu_mania, "osu-mania",
                                                 std::move(source_field), std::string(name),
                                                 source_order}});
        visual_resources.emplace(key, *resource);
        return resource;
    }

  private:
    void add_audio_role(resource_id_t resource, resource_role_t role) {
        const auto existing = std::ranges::find(song.resources, resource, &resource_entry_t::id);
        if (existing != song.resources.end() &&
            std::ranges::find(existing->roles, role) == existing->roles.end())
            existing->roles.push_back(role);
    }

    auto is_resource_missing(const std::filesystem::path& path) const -> bool {
        if (!options.asset_base_directory) return true;
        std::error_code error;
        return !std::filesystem::exists(*options.asset_base_directory / path, error) || error;
    }

    song_document_t& song;
    const osu_mania_parse_options_t& options;
    fail_t fail;
    std::unordered_map<std::string, resource_id_t> audio_resources;
    std::unordered_map<std::string, resource_id_t> visual_resources;
    id_allocator_t asset_ids;
    id_allocator_t resource_ids;
};

template <typename fail_t>
auto read_osu_hitsample(const hit_object_t& object, fail_t&& fail) -> osu_hitsample_t {
    std::array<std::int64_t, 4> values{};
    const auto parts = split(object.hit_sample, ':');
    const auto offset = object.end_time ? std::size_t{1} : std::size_t{0};
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (offset + index >= parts.size() || parts[offset + index].empty()) continue;
        if (!parse_integer(parts[offset + index], values[index]))
            fail(osu_mania_parse_diagnostic_code_t::invalid_hit_object,
                 "hitSample settings must be integers", object.order);
    }
    osu_hitsample_t sample{
        .whistle = (object.hit_sound & 2) != 0,
        .finish = (object.hit_sound & 4) != 0,
        .clap = (object.hit_sound & 8) != 0,
        .normal_set = static_cast<osu_sample_set_t>(values[0]),
        .addition_set = static_cast<osu_sample_set_t>(values[1]),
        .custom_index = values[2], .volume = values[3]};
    if (parts.size() > offset + 4) sample.filename = parts[offset + 4];
    if (!sample.is_valid() || object.hit_sound < 0 || object.hit_sound > 15 ||
        values[0] < 0 || values[0] > 3 || values[1] < 0 || values[1] > 3)
        fail(osu_mania_parse_diagnostic_code_t::invalid_hit_object,
             "hitSample set, index, volume, filename or hitsound flags are invalid", object.order);
    return sample;
}

template <typename position_t, typename object_id_t, typename fail_t>
void append_osu_hit_notes(chart_document_t& chart, const std::vector<hit_object_t>& objects,
                          const std::vector<std::optional<resource_id_t>>& samples,
                          std::int64_t keys, position_t&& position_at,
                          object_id_t&& take_object_id, format_metadata_t& source_group,
                          bool& quantized,
                          fail_t&& fail) {
    const auto measures = osu_measure_index(chart, fail);
    for (std::size_t index = 0; index < objects.size(); ++index) {
        const auto& object = objects[index];
        const auto position = position_at(object.time);
        auto end = object.end_time ? position_at(*object.end_time) : std::nullopt;
        if (!position || (object.end_time && !end))
            fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                 "hit object falls outside the derived measure timeline", object.order);
        if (object.end_time && *object.end_time > object.time)
            end = positive_hold_end(measures, *position, *end, quantized, fail, object.order);
        const auto id = take_object_id(object.order);
        const auto column = std::min(static_cast<std::uint64_t>(object.x * keys / 512),
                                     static_cast<std::uint64_t>(keys - 1));
        note_t note;
        note.id = id;
        note.position = *position;
        note.lane = lane_id_t{column + 1};
        note.kind = object.end_time ? note_kind_t::hold : note_kind_t::tap;
        note.end = end;
        note.sound = samples[index];
        note.osu_hitsample = read_osu_hitsample(object, fail);
        note.provenance = {format_family_t::osu_mania, "osu-mania", "HitObjects",
                           object.raw_line, object.order};
        chart.measures[static_cast<std::size_t>(position->measure.value - 1)].notes.push_back(note);
        retain_osu_source_value(source_group, "osu.hitobject." + std::to_string(id.value) + ".time",
                                object.time_spelling, object.order, false);
        if (object.end_time)
            retain_osu_source_value(source_group,
                                    "osu.hitobject." + std::to_string(id.value) + ".end_time",
                                    *object.end_time_spelling, object.order, false);
    }
}

auto timing_points_in_time_order(std::vector<timing_point_t> points) -> std::vector<timing_point_t> {
    std::ranges::stable_sort(points, [](const auto& left, const auto& right) {
        if (left.time != right.time) return left.time < right.time;
        return left.order < right.order;
    });
    return points;
}

// osu! returns SV to 1x at every red line, unless a green line at the same time sets it. These are
// the source orders of the red lines that end a different SV.
auto osu_sv_reset_orders(const std::vector<timing_point_t>& points) -> std::set<std::size_t> {
    constexpr long double normal_sv_beat_length = -100.0L;
    std::set<long double> green_times;
    for (const auto& point : points)
        if (!point.uninherited) green_times.insert(point.time);
    std::set<std::size_t> resets;
    auto active = normal_sv_beat_length;
    for (const auto& point : timing_points_in_time_order(points)) {
        if (!point.uninherited) {
            active = point.beat_length;
        } else if (active != normal_sv_beat_length && !green_times.contains(point.time)) {
            resets.insert(point.order);
            active = normal_sv_beat_length;
        }
    }
    return resets;
}

template <typename position_t, typename object_id_t, typename fail_t>
void append_osu_timing_points(chart_document_t& chart,
                              const std::vector<timing_point_t>& points,
                              const std::unordered_map<std::size_t, signed_rational_t>& adjusted_bpms,
                              position_t&& position_at, object_id_t&& take_object_id,
                              fail_t&& fail) {
    const auto sv_resets = osu_sv_reset_orders(points);
    for (const auto& point : points) {
        const auto position = position_at(point.time);
        if (!position)
            fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                 "timing point falls outside the derived measure timeline", point.order);
        const source_provenance_t provenance{format_family_t::osu_mania, "osu-mania",
                                             "TimingPoints", point.raw_line, point.order};
        if (sv_resets.contains(point.order))
            chart.scrolls.push_back({.id = take_object_id(point.order), .position = *position,
                                     .multiplier = {1, 1}, .provenance = provenance});
        if (point.uninherited) {
            const auto adjusted = adjusted_bpms.find(point.order);
            const auto bpm = adjusted == adjusted_bpms.end()
                                 ? rationalize(60'000.0L / point.beat_length)
                                 : std::optional<rational_t>{};
            if (adjusted != adjusted_bpms.end()) {
                chart.bpms.push_back({.id = take_object_id(point.order), .position = *position,
                                      .beats_per_minute = adjusted->second,
                                      .provenance = provenance});
                continue;
            }
            if (!bpm || bpm->numerator > static_cast<std::uint64_t>(INT64_MAX))
                fail(osu_mania_parse_diagnostic_code_t::invalid_timing_point,
                     "BPM cannot be represented by the exact editor timing model", point.order);
            chart.bpms.push_back({.id = take_object_id(point.order),
                                  .position = *position,
                                  .beats_per_minute = {static_cast<std::int64_t>(bpm->numerator),
                                                       bpm->denominator},
                                  .provenance = provenance});
            continue;
        }
        const auto multiplier = rationalize(100.0L / -point.beat_length);
        if (!multiplier || multiplier->numerator > static_cast<std::uint64_t>(INT64_MAX))
            fail(osu_mania_parse_diagnostic_code_t::invalid_timing_point,
                 "inherited scroll multiplier cannot be represented exactly", point.order);
        chart.scrolls.push_back({.id = take_object_id(point.order),
                                 .position = *position,
                                 .multiplier = {static_cast<std::int64_t>(multiplier->numerator),
                                                multiplier->denominator},
                                 .provenance = provenance});
    }
}

template <typename position_t, typename object_id_t>
void append_osu_kiai(chart_document_t& chart, const std::vector<timing_point_t>& points,
                     position_t&& position_at, object_id_t&& take_object_id) {
    std::optional<std::uint32_t> prior_effects;
    for (const auto& point : timing_points_in_time_order(points)) {
        if (prior_effects && *prior_effects == point.effects) continue;
        const auto position = position_at(point.time);
        if (!position) continue;
        chart.kiai.push_back({.id = take_object_id(point.order),
                              .position = *position,
                              .enabled = (point.effects & 1U) != 0,
                              .retained_effect_bits = point.effects,
                              .provenance = {format_family_t::osu_mania, "osu-mania",
                                             "TimingPoints.effects", point.raw_line, point.order}});
        prior_effects = point.effects;
    }
}

template <typename position_t, typename object_id_t>
void append_osu_bga_events(chart_document_t& chart,
                           const std::vector<pending_visual_t>& visuals,
                           const std::vector<std::optional<resource_id_t>>& resources,
                           position_t&& position_at, object_id_t&& take_object_id,
                           format_metadata_t& source_group) {
    for (std::size_t index = 0; index < visuals.size(); ++index) {
        const auto position = position_at(visuals[index].time);
        if (!position || !resources[index]) continue;
        const auto event_id = take_object_id(visuals[index].order);
        if (!visuals[index].offsets.empty())
            retain_osu_source_value(source_group,
                                    "osu.event." + std::to_string(event_id.value) + ".offset",
                                    visuals[index].offsets, visuals[index].order, false);
        chart.bga_events.push_back({.id = event_id,
                                    .position = *position,
                                    .resource = *resources[index],
                                    .kind = visuals[index].event_kind,
                                    .provenance = {format_family_t::osu_mania, "osu-mania", "Events",
                                                   visuals[index].path, visuals[index].order}});
    }
}

template <typename resource_catalog_t, typename position_t, typename object_id_t, typename fail_t>
auto append_osu_event_resources(chart_document_t& chart,
                                const std::vector<pending_resource_t>& events,
                                resource_catalog_t& resources, position_t&& position_at,
                                object_id_t&& take_object_id, format_metadata_t& source_group,
                                fail_t&& fail)
    -> std::optional<decltype(take_object_id(0))> {
    if (!std::ranges::any_of(events, [](const auto& event) { return event.sample_event; }))
        return std::nullopt;
    const auto source_lane = take_object_id(0);
    chart.bgm_source_lanes.push_back(
        {.id = source_lane, .name = "osu! samples", .source_order = 0});
    for (const auto& event : events) {
        if (event.kind != asset_kind_t::audio) {
            resources.add_visual(event.path, event.kind, event.role, "Events.resource", event.order);
            continue;
        }
        const auto sound = resources.add_audio(event.path, event.role, "Events.resource", event.order);
        if (!event.sample_event || !event.time || !sound) continue;
        const auto position = position_at(*event.time);
        if (!position)
            fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                 "sample event falls outside the derived measure timeline", event.order);
        const auto event_id = take_object_id(event.order);
        retain_osu_source_value(source_group,
                                "osu.event." + std::to_string(event_id.value) + ".sample",
                                event.sample_fields, event.order, false);
        chart.measures[static_cast<std::size_t>(position->measure.value - 1)].bgm_events.push_back(
            {.id = event_id,
             .position = *position,
             .source_lane = source_lane,
             .sound = *sound,
             .provenance = {format_family_t::osu_mania, "osu-mania", "Events", event.path,
                            event.order}});
    }
    return source_lane;
}

void append_osu_timing_warnings(std::vector<osu_mania_parse_diagnostic_t>& diagnostics,
                                const std::vector<timing_point_t>& anchors, std::uint64_t divisions,
                                bool quantized) {
    const auto warn = [&](osu_mania_parse_diagnostic_code_t code, std::string message) {
        diagnostics.push_back({diagnostic_severity_t::warning, code, std::move(message), {0, std::nullopt}});
    };
    constexpr auto usual_divisions = default_divisions_per_standard_measure;
    if (quantized && divisions == usual_divisions)
        warn(osu_mania_parse_diagnostic_code_t::timing_quantization,
             "Some osu! times fall between the editor's rows. BPMs were adjusted to keep every section on time, "
             "and unmoved notes keep their original times on export");
    else if (quantized)
        warn(osu_mania_parse_diagnostic_code_t::timing_quantization,
             "Short red lines needed a finer grid: " + std::to_string(divisions) +
             " rows per 4/4 measure instead of " + std::to_string(usual_divisions));
    if (const auto reversed = std::ranges::count_if(anchors, &timing_point_t::reversed); reversed > 0)
        warn(osu_mania_parse_diagnostic_code_t::reversed_timing,
             "Red lines with a negative beat length: " + std::to_string(reversed) + ". They scroll forwards here; "
             "an osu! export writes them negative again unless you change their BPM");
}

auto read_osu_mania(std::span<const std::byte> bytes, osu_mania_parse_options_t options)
    -> osu_mania_parse_outcome_t {
    osu_mania_parse_outcome_t result{};
    const auto fail = [&](osu_mania_parse_diagnostic_code_t code, std::string message,
                          std::size_t order = 0,
                          std::optional<std::size_t> offset = std::nullopt) -> void {
        format_detail::throw_format_failure(osu_mania_parse_diagnostic_t{
            .code = code, .message = std::move(message), .location = {order, offset}});
    };
    try {
        std::string source;
        const auto bom_size = decode_osu_source(bytes, options, source, fail);
        const auto text = std::string_view{source}.substr(bom_size);

        auto scanned = scan_source_lines(text, bom_size, options, fail);
        auto fields = std::move(scanned.fields);
        const auto format_version = scanned.format_version;
        auto partitioned = partition_osu_sections(scanned.lines, options, fail);
        fields.insert(fields.end(), std::make_move_iterator(partitioned.fields.begin()),
                      std::make_move_iterator(partitioned.fields.end()));
        auto event_lines = std::move(partitioned.events);
        auto timing_lines = std::move(partitioned.timing);
        auto hit_lines = std::move(partitioned.hit_objects);
        const auto keys = validate_osu_mania_keys(fields, fail);

        std::size_t expanded_event_count{};
        const auto account_events = [&](std::size_t count) {
            if (count > options.max_events - expanded_event_count) {
                fail(osu_mania_parse_diagnostic_code_t::event_limit,
                     "osu! source exceeds the configured event limit");
            }
            expanded_event_count += count;
        };
        account_events(timing_lines.size());
        account_events(hit_lines.size());
        account_events(event_lines.size());
        if (const auto bookmarks = find_osu_value(fields, "Editor", "Bookmarks");
            bookmarks && !trim(*bookmarks).empty()) {
            std::size_t bookmark_count{1};
            for (const auto character : *bookmarks) {
                if (character == ',') {
                    if (bookmark_count == std::numeric_limits<std::size_t>::max()) {
                        fail(osu_mania_parse_diagnostic_code_t::event_limit,
                             "osu! bookmark count overflows the supported range");
                    }
                    ++bookmark_count;
                }
            }
            account_events(bookmark_count);
        }
        auto timing_points = parse_timing_points(timing_lines, fail);
        std::vector<hit_object_t> hit_objects;
        hit_objects.reserve(hit_lines.size());
        for (const auto& line : hit_lines)
            hit_objects.push_back(parse_hit_object_line(line, *format_version, fail));
        refine_osu_anchor_phases(timing_points, hit_objects);

        auto parsed_events = parse_event_lines(event_lines, fail);
        auto visuals = std::move(parsed_events.visuals);
        auto event_resources = std::move(parsed_events.resources);
        auto storyboard_lines = std::move(parsed_events.storyboard_lines);

        auto embedded_storyboard = parse_embedded_storyboard(
            storyboard_lines, options, fail, account_events);

        auto geometry = derive_timing_geometry(timing_points, hit_objects, visuals, event_resources, options, fail);
        const auto& anchors = geometry.anchors;
        const auto& timeline = geometry.timeline;
        const auto& suppressed_lines = geometry.suppressed_lines;
        bool timing_quantized{};
        auto [measure_lengths, divisions] = derive_measure_lengths(timeline, anchors, timing_quantized, fail);

        song_document_t song;
        song.id = song_id_t{1};
        chart_document_t chart;
        chart.id = chart_id_t{1};
        chart.source_family = format_family_t::osu_mania;
        chart.divisions_per_standard_measure = divisions;
        chart.beat_zero_audio_offset_seconds = source_origin_seconds(timeline.front().time, fail);
        const auto source_bytes =
            std::make_shared<const std::vector<std::byte>>(bytes.begin(), bytes.end());
        auto source_group = make_source_group(source_bytes, fields, event_lines, timing_lines,
                                              hit_lines);
        retain_osu_source_value(source_group, "osu.import.explicit_source_origin", "1", 0, false);

        populate_osu_metadata(song, chart, fields, std::move(embedded_storyboard), source_group);
        id_allocator_t object_ids;
        const auto take_object_id = [&](std::size_t source_order) -> object_id_t {
            const auto id = allocate_id<object_id_t>(object_ids);
            if (!id)
                fail(osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                     "chart object ID space is exhausted", source_order);
            return *id;
        };
        auto measure_plan = make_editable_measures(measure_lengths, timeline, anchors, divisions,
                                                   timing_quantized, fail);
        chart.measures = std::move(measure_plan.measures);
        auto geometries = std::move(measure_plan.geometries);
        const auto position_at = [&](long double time) {
            return position_at_time(time, geometries, chart.measures, anchors, divisions);
        };
        ensure_hold_tail_room(chart, geometries, hit_objects, anchors.back().beat_length,
                               options.max_measures, position_at, fail);

        append_osu_layout(chart, keys, find_osu_value(fields, "General", "SpecialStyle") == "1",
                          take_object_id);

        osu_resource_catalog_t resource_catalog{song, options, fail};
        if (const auto audio = find_osu_value(fields, "General", "AudioFilename");
            audio && !audio->empty() && *audio != osu_virtual_audio) {
            resource_catalog.add_audio(*audio, resource_role_t::music, "General.AudioFilename", 0);
        }
        auto hit_samples = resolve_hit_samples(hit_objects, resource_catalog);
        auto visual_event_resources = resolve_visual_resources(visuals, resource_catalog);
        const auto sample_source_lane = append_osu_event_resources(
            chart, event_resources, resource_catalog, position_at, take_object_id, source_group,
            fail);
        (void)sample_source_lane;
        resource_catalog.add_skin_samples();

        append_osu_hit_notes(chart, hit_objects, hit_samples, keys, position_at,
                             take_object_id, source_group, timing_quantized, fail);

        const auto adjusted_bpms = adjusted_osu_bpms(chart, anchors, geometries.back().end,
                                                    position_at, fail);
        append_osu_timing_points(chart, timing_points, adjusted_bpms, position_at,
                                 take_object_id, fail);
        append_initial_osu_bpm(chart, anchors, timeline.front().time, position_at,
                               take_object_id, fail);
        append_osu_kiai(chart, timing_points, position_at, take_object_id);
        for (const auto& [source_order, displacement] : suppressed_lines) {
            retain_osu_source_value(source_group, "osu.suppressed_bar_line_displacement_ms", format_double(displacement),
                         source_order, false);
        }
        append_osu_bga_events(chart, visuals, visual_event_resources, position_at, take_object_id,
                              source_group);
        append_osu_bookmarks(chart, find_osu_value(fields, "Editor", "Bookmarks"),
                             take_object_id, fail);

        // Resource paths, storyboard/event rows and every unnormalized metadata
        // field remain addressable in the ordered source group above.
        chart.metadata.format_groups.front().ordered_fields = source_group.ordered_fields;
        chart.metadata.format_groups.front().ordered_field_source_orders =
            source_group.ordered_field_source_orders;
        song.metadata.format_groups.front().ordered_fields = source_group.ordered_fields;
        song.metadata.format_groups.front().ordered_field_source_orders =
            source_group.ordered_field_source_orders;
        if (const auto preview = find_osu_value(fields, "General", "PreviewTime"))
            song.metadata.preview = song_preview_t::from_osu_preview_time(*preview);

        if (!materialize_osu_sample_controls(chart)) fail(osu_mania_parse_diagnostic_code_t::event_limit,
            "Cannot allocate sample-control point identities.");
        song.charts.push_back(std::move(chart));
        result.value = std::move(song);
        append_osu_timing_warnings(result.diagnostics, anchors, divisions, timing_quantized);
    } catch (const format_detail::format_failure_t<osu_mania_parse_diagnostic_t>& failure) {
        result.value.reset();
        result.diagnostics.push_back(failure.diagnostic);
    } catch (const std::exception& error) {
        result.value.reset();
        result.diagnostics.push_back({diagnostic_severity_t::error,
                                      osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                                      std::string("osu! import failed atomically: ") + error.what(),
                                      {0, std::nullopt}});
    } catch (...) {
        result.value.reset();
        result.diagnostics.push_back({diagnostic_severity_t::error,
                                      osu_mania_parse_diagnostic_code_t::internal_conversion_error,
                                      "osu! import failed atomically", {0, std::nullopt}});
    }
    return result;
}

} // namespace
} // namespace osu_mania_detail

auto parse_osu_mania_bytes(std::span<const std::byte> bytes, osu_mania_parse_options_t options)
    -> osu_mania_parse_outcome_t {
    return osu_mania_detail::read_osu_mania(bytes, std::move(options));
}

} // namespace wormedit
