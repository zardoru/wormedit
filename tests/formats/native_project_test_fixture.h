#pragma once

// Shared fixtures for the native project tests (native_project_tests.cpp and its topic splits).

#include "formats/native_project_migrations.h"

#include <wormedit/core/storyboard.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wormedit::native_project_test {

inline auto read_binary(const std::filesystem::path& path) -> std::vector<std::byte> {
    std::ifstream stream(path, std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(stream),
                             std::istreambuf_iterator<char>()};
    std::vector<std::byte> bytes;
    bytes.reserve(source.size());
    for (const auto character : source) {
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(character)));
    }
    return bytes;
}

inline auto has_code(const std::vector<wormedit::native_project_diagnostic_t>& diagnostics,
                     wormedit::native_project_diagnostic_code_t code) -> bool {
    return std::ranges::any_of(diagnostics,
                               [code](const auto& diagnostic) { return diagnostic.code == code; });
}

inline auto fixture_path(std::string_view family, std::string_view name) -> std::filesystem::path {
    return std::filesystem::path(WORMEDIT_FIXTURE_DIR) / family / name;
}

inline auto rich_bmson_song() -> wormedit::song_document_t {
    const auto bytes = read_binary(fixture_path("bmson", "slicing-and-mixed-sounds.bmson"));
    auto parsed = wormedit::parse_bmson_bytes(bytes);
    if (!parsed.value.has_value()) {
        return {};
    }
    auto song = std::move(*parsed.value);
    song.revision = 42;
    song.metadata.ordered_search_tags = {"vocal", "challenge"};
    auto& chart = song.charts.front();
    chart.metadata.rating = wormedit::signed_rational_t{13, 2};
    chart.semantic_layers.push_back({
        .id = wormedit::layer_id_t{900},
        .name = "Vocals",
        .color = {255, 220, 0, 192},
        .visible = false,
        .locked = true,
    });
    for (auto& measure : chart.measures) {
        if (!measure.notes.empty()) {
            measure.notes.front().semantic_layers = {wormedit::layer_id_t{900}};
            measure.notes.front().label = "pickup";
        }
        if (!measure.bgm_events.empty())
            measure.bgm_events.front().semantic_layers = {wormedit::layer_id_t{900}};
    }
    chart.bookmarks.push_back({
        .id = wormedit::object_id_t{901},
        .label = "mix check",
        .anchor = wormedit::marker_anchor_t::audio_time,
        .audio_milliseconds = 1250,
    });
    chart.sections.push_back({
        .id = wormedit::object_id_t{902},
        .label = "verse",
        .anchor = wormedit::marker_anchor_t::beat,
        .beat_span = wormedit::position_span_t{{chart.measures.front().id, 0},
                                               {chart.measures.back().id, 0}},
    });
    song.midi_assets.push_back({
        .id = wormedit::asset_id_t{903},
        .source_path = std::filesystem::path{"midi/reference.mid"},
        .ticks_per_quarter = 480,
        .events = {{.tick = 240,
                    .channel = 2,
                    .data = {std::byte{0x90}, std::byte{0x3c}, std::byte{0x7f}}}},
    });
    if (!song.audio_assets.empty()) {
        song.generator_recipes.push_back({
            .id = wormedit::recipe_id_t{904},
            .api_version = "1",
            .source_path = std::filesystem::path{"scripts/pattern.lua"},
            .input_assets = {{.asset = song.audio_assets.front().id}},
            .parameters = {{.name = "density", .serialized_value = "0.75"}},
            .seed = 0x1234,
            .source_hash = "sha256:fixture",
        });
    }
    const auto parsed_storyboard =
        wormedit::parse_osb("[Events]\n"
                            "Sprite,Foreground,Centre,\"sprites/a.png\",320,240\n"
                            " L,100,2\n"
                            "  L,20,3\n"
                            "   F,0,0,250,0,1\n"
                            "   _P,0,1,2,H\n"
                            "[RetainedDirective]\n");
    song.storyboards.push_back({
        .id = wormedit::storyboard_id_t{905},
        .name = "Main",
        .retained_source_lines = {"Sprite,Background,Centre,background.png"},
        .model = parsed_storyboard.value,
    });
    const auto first_measure = chart.measures.front().id;
    chart.sv_recipes.push_back({
        .id = wormedit::recipe_id_t{10000},
        .name = "chorus scroll",
        .range = {{first_measure, 0}, {first_measure, 1}},
        .output = wormedit::sv_recipe_output_t::sv,
        .curve = wormedit::sv_recipe_curve_t::linear,
        .parameters = {.value_from = {3, 4}, .value_to = {2, 1}},
    });
    song.output_groups.push_back({
        .name = "BMSON release",
        .family = wormedit::format_family_t::bmson,
        .charts = {chart.id},
        .relative_output_path = std::filesystem::path{"exports/chart.bmson"},
        .existing_files = wormedit::existing_files_policy_t::replace,
    });
    song.quantization_presets.push_back({
        .name = "Triplet ends",
        .divisions = 3,
        .space = wormedit::quantization_space_t::authored_measure,
        .tie = wormedit::quantization_tie_t::later,
        .holds = wormedit::quantization_hold_t::start_only,
    });
    return song;
}

inline auto prepare_bgm_event(wormedit::song_document_t& song, bool assign_layer) -> bool {
    auto& chart = song.charts.front();
    const auto lane_id = wormedit::object_id_t{987'654'322};
    const auto audio_resource = std::ranges::find_if(song.resources, [](const auto& resource) {
        return std::ranges::any_of(resource.roles, [](const auto role) {
            return role == wormedit::resource_role_t::sample ||
                   role == wormedit::resource_role_t::bgm ||
                   role == wormedit::resource_role_t::music;
        });
    });
    if (chart.source_family == wormedit::format_family_t::bmson &&
        audio_resource == song.resources.end()) return false;
    const auto sound = chart.source_family == wormedit::format_family_t::bmson
                           ? std::optional{audio_resource->id}
                           : std::optional<wormedit::resource_id_t>{};
    if (chart.bgm_source_lanes.empty())
        chart.bgm_source_lanes.push_back({.id = lane_id, .name = "BGM"});
    const auto any_events = std::ranges::any_of(chart.measures, [](const auto& measure) {
        return !measure.bgm_events.empty();
    });
    if (!any_events && !chart.measures.empty()) {
        chart.measures.front().bgm_events.push_back({.id = wormedit::object_id_t{987'654'321},
            .position = {chart.measures.front().id, 0},
            .source_lane = chart.bgm_source_lanes.front().id, .sound = sound});
    }
    if (assign_layer && std::ranges::none_of(chart.semantic_layers, [](const auto& layer) {
            return layer.id == wormedit::layer_id_t{900};
        })) {
        chart.semantic_layers.push_back({.id = wormedit::layer_id_t{900}, .name = "BGM",
                                         .color = {20, 40, 60, 255}});
    }
    auto found_event = false;
    for (auto& measure : chart.measures)
        for (auto& event : measure.bgm_events) {
            if (!event.sound && sound) event.sound = sound;
            if (assign_layer) event.semantic_layers = {wormedit::layer_id_t{900}};
            found_event = true;
        }
    return found_event;
}

// Tests of schema upgrades stop before the separate public scoped-owner migration.
inline auto decode_native_schema(std::string_view bytes) -> wormedit::native_project_parse_outcome_t {
    return wormedit::native_project_internal::parse_native_project_with_migrations(bytes, {},
        wormedit::current_document_schema_version, wormedit::native_project_internal::default_migrations());
}

template <typename T>
void check_bmson_condition(const T& condition, std::source_location where = std::source_location::current()) {
    INFO("Native assertion at " << where.line());
    CHECK(static_cast<bool>(condition));
}

template <typename T>
void require_bmson_condition(const T& condition) { REQUIRE(static_cast<bool>(condition)); }

} // namespace wormedit::native_project_test
