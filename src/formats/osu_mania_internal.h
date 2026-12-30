#pragma once

// Types and text helpers shared by the osu!mania reader, its timing reconstruction and the writer.

#include "../core/chart_object_ids.h"
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/metadata_inheritance.h>
#include "../core/osu_line_fields.h"
#include "../core/text_util.h"
#include "format_failure.h"
#include <wormedit/core/relative_path.h>
#include <wormedit/formats/osu_mania.h>

#include <wormedit/core/rational.h>
#include <wormedit/core/numeric_text.h>
#include <wormedit/core/sv_recipe.h>
#include <wormedit/core/lane_profiles.h>
#include <wormedit/core/timing.h>
#include <wormedit/core/snap.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <ranges>
#include <set>
#include <span>
#include <string_view>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace wormedit::osu_mania_detail {


struct source_line_t {
    std::string_view text;
    std::string_view raw_text;
    std::string section;
    std::size_t order{};
    std::size_t byte_offset{};
};

struct field_t {
    std::string section;
    std::string key;
    std::string value;
    std::string raw_line;
    std::size_t order{};
};

struct timing_point_t {
    long double time{};
    long double beat_length{};
    std::int64_t meter{4};
    std::int64_t sample_set{};
    std::int64_t sample_index{};
    std::int64_t volume{};
    bool uninherited{};
    // A red line with a negative beat length; beat_length is then its size.
    bool reversed{};
    std::uint32_t effects{};
    std::size_t order{};
    std::string raw_line;
};

struct hit_object_t {
    std::int64_t x{};
    long double time{};
    std::string time_spelling;
    std::uint64_t type{};
    std::int64_t hit_sound{};
    std::optional<long double> end_time;
    std::optional<std::string> end_time_spelling;
    std::string hit_sample;
    std::string raw_line;
    std::size_t order{};
};

struct pending_visual_t {
    long double time{};
    std::string path;
    asset_kind_t kind{asset_kind_t::image};
    visual_event_kind_t event_kind{visual_event_kind_t::background};
    std::size_t order{};
    // "xOffset,yOffset" as spelled in the source, empty when absent.
    std::string offsets;
};

struct pending_resource_t {
    std::string path;
    asset_kind_t kind{asset_kind_t::audio};
    resource_role_t role{resource_role_t::sample};
    std::size_t order{};
    std::optional<long double> time;
    bool sample_event{};
    // "layer,volume" as spelled in the source, empty when absent.
    std::string sample_fields;
};

struct parsed_event_lines_t {
    std::vector<pending_visual_t> visuals;
    std::vector<pending_resource_t> resources;
    std::vector<source_line_t> storyboard_lines;
};

struct timeline_line_t {
    long double time{};
    long double beat_length{};
    std::int64_t meter_numerator{4};
    std::int64_t meter_denominator{4};
    bool begins_at_timing_point{};
};

struct measure_geometry_t {
    long double begin{};
    long double end{};
    std::uint64_t capacity{};
    std::vector<std::pair<long double, std::uint64_t>> row_boundaries;
};

struct timing_geometry_plan_t {
    std::vector<timing_point_t> anchors;
    std::vector<timeline_line_t> timeline;
    std::vector<std::pair<std::size_t, long double>> suppressed_lines;
};

struct editable_measure_plan_t {
    std::vector<measure_chunk_t> measures;
    std::vector<measure_geometry_t> geometries;
};

struct source_scan_result_t {
    std::vector<source_line_t> lines;
    std::vector<field_t> fields;
    std::optional<std::uint32_t> format_version;
};

struct osu_section_lines_t {
    std::vector<field_t> fields;
    std::vector<source_line_t> events;
    std::vector<source_line_t> timing;
    std::vector<source_line_t> hit_objects;
};

struct metadata_budget_t {
    std::size_t count{};
    std::size_t bytes{};
};

struct retained_source_entry_t {
    std::size_t order{};
    std::string key;
    std::string value;
};


inline constexpr long double barline_alignment_tolerance_ms = 1.0L;

inline constexpr std::uint32_t lazer_osu_version = 128;

// What AudioFilename says when a map has no music, only its hit and event sounds. It is not a file.
inline constexpr std::string_view osu_virtual_audio = "virtual";
// Stable versions whose mania fields read alike. Before v5, osu! shifts every time by 24 ms.
inline constexpr auto is_stable_osu_version(std::uint32_t version) -> bool {
    return version >= 5 && version <= 14;
}
inline constexpr auto is_supported_osu_version(std::uint32_t version) -> bool {
    return is_stable_osu_version(version) || version == lazer_osu_version;
}

inline auto trim(std::string_view text) -> std::string_view {
    return text_util::trim(text, " \t\r");
}

inline auto valid_utf8(std::string_view text) -> std::optional<std::size_t> {
    return text_util::invalid_utf8_offset(text);
}

template <class Integer> auto parse_integer(std::string_view text, Integer& value) -> bool {
    return wormedit::parse_integer(trim(text), value);
}

inline auto parse_number(std::string_view text, long double& value) -> bool {
    const auto parsed = parse_finite_double(trim(text));
    if (!parsed)
        return false;
    value = static_cast<long double>(*parsed);
    return true;
}

inline auto split(std::string_view text, char delimiter) -> std::vector<std::string_view> {
    std::vector<std::string_view> fields;
    while (true) {
        const auto position = text.find(delimiter);
        if (position == std::string_view::npos) {
            fields.push_back(text);
            return fields;
        }
        fields.push_back(text.substr(0, position));
        text.remove_prefix(position + 1);
    }
}

using text_util::path_from_utf8;

inline auto rationalize(long double value, std::uint64_t maximum_denominator = 1'000'000'000ULL)
    -> std::optional<rational_t> {
    if (!std::isfinite(value) || value <= 0.0L ||
        value > static_cast<long double>(std::numeric_limits<double>::max()))
        return std::nullopt;
    const auto result = rationalized_value_t::from(static_cast<double>(value),
                                                  {.maximum_denominator = maximum_denominator,
                                                   .iteration_limit = 96,
                                                   .maximum_absolute_error = 1.0e-10L});
    return result ? std::optional{result->value} : std::nullopt;
}

inline auto format_double(long double value) -> std::string {
    char buffer[96];
    const auto converted =
        std::to_chars(std::begin(buffer), std::end(buffer), static_cast<double>(value),
                      std::chars_format::general, std::numeric_limits<double>::max_digits10);
    if (converted.ec != std::errc{})
        return {};
    return std::string(buffer, converted.ptr);
}

} // namespace wormedit::osu_mania_detail
