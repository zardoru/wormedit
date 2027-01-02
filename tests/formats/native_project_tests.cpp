#include "../support/temporary_directory.h"
#include "../support/timing_links_fixture.h"
#include "native_project_test_fixture.h"

#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/storyboard.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/native_project.h>
#include <wormedit/formats/native_project_storage.h>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit::native_project_test;

TEST_CASE("native project deterministically round-trips rich editor state",
          "[unit][format][native-project]") {
    const auto song = rich_bmson_song();
    auto round_trip_song = song;
    REQUIRE_FALSE(round_trip_song.charts.empty());
    REQUIRE(prepare_bgm_event(round_trip_song, true));
    REQUIRE(wormedit::validate_document(round_trip_song).empty());

    const auto written = wormedit::write_native_project(round_trip_song);
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
    CHECK(written.value->find("\"wormedit-project\"") != std::string::npos);
    CHECK(written.value->find("\"generator_recipes\"") != std::string::npos);
    CHECK(written.value->find("\"semantic_layers\"") != std::string::npos);
    CHECK(written.value->find("\"sound_channel_event\"") != std::string::npos);

    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value.has_value());
    CHECK(parsed.ok());
    CHECK(parsed.value->revision == 42);
    CHECK(parsed.value->charts.front().semantic_layers.front().name == "Vocals");
    const auto has_layered_bgm = std::ranges::any_of(
        parsed.value->charts.front().measures, [](const auto& measure) {
            return std::ranges::any_of(measure.bgm_events, [](const auto& event) {
                return event.semantic_layers == std::vector{wormedit::layer_id_t{900}};
            });
        });
    CHECK(has_layered_bgm);
    CHECK(parsed.value->midi_assets.front().events.front().data ==
          std::vector<std::byte>{std::byte{0x90}, std::byte{0x3c}, std::byte{0x7f}});
    REQUIRE_FALSE(parsed.value->generator_recipes.empty());
    CHECK(parsed.value->generator_recipes.front().source_path.generic_string() ==
          "scripts/pattern.lua");
    CHECK(parsed.value->output_groups.front().relative_output_path.generic_string() ==
          "exports/chart.bmson");
    CHECK(parsed.value->charts.front().bookmarks.back().audio_milliseconds == 1250);
    const auto& original_note = song.charts.front().measures.front().notes.front();
    const auto& parsed_note = parsed.value->charts.front().measures.front().notes.front();
    CHECK(parsed_note.sound_channel_event == original_note.sound_channel_event);
    REQUIRE(parsed.value->charts.front().sv_recipes.size() == 1);
    CHECK(parsed.value->charts.front().sv_recipes.front().id == wormedit::recipe_id_t{10000});
    CHECK(parsed.value->charts.front().sv_recipes.front().enabled);
    REQUIRE(parsed.value->charts.front().sections.back().beat_span.has_value());
    REQUIRE(song.charts.front().sections.back().beat_span.has_value());
    CHECK(parsed.value->charts.front().sections.back().beat_span->begin ==
          song.charts.front().sections.back().beat_span->begin);
    CHECK(parsed.value->charts.front().sections.back().beat_span->end ==
          song.charts.front().sections.back().beat_span->end);
    REQUIRE(parsed.value->storyboards.front().model.has_value());
    REQUIRE(parsed.value->storyboards.front().model->sprites.size() == 1);
    REQUIRE(parsed.value->storyboards.front().model->sprites.front().nodes.size() == 1);
    CHECK(parsed.value->storyboards.front().model->sprites.front().nodes.front().kind ==
          wormedit::storyboard_node_kind_t::loop);
    CHECK(parsed.value->storyboards.front()
              .model->sprites.front()
              .nodes.front()
              .children.front()
              .kind == wormedit::storyboard_node_kind_t::loop);
    CHECK(parsed.value->storyboards.front().model->retained_top_level_lines.size() == 2);
    const auto emitted_storyboard = wormedit::emit_osb(*parsed.value->storyboards.front().model);
    REQUIRE(emitted_storyboard.value);
    const auto reparsed_storyboard = wormedit::parse_osb(*emitted_storyboard.value);
    REQUIRE(reparsed_storyboard.value);
    CHECK(wormedit::storyboard_semantically_equal(*parsed.value->storyboards.front().model,
                                                  *reparsed_storyboard.value));

    const auto rewritten = wormedit::write_native_project(*parsed.value);
    REQUIRE(rewritten.value.has_value());
    CHECK(*rewritten.value == *written.value);

    auto legacy_links = nlohmann::json::parse(*written.value);
    for (auto& measure : legacy_links["document"]["charts"][0]["measures"]) {
        for (auto& note : measure["notes"]) note.erase("sound_channel_event");
        for (auto& event : measure["bgm_events"]) event.erase("sound_channel_event");
    }
    const auto parsed_legacy_links = wormedit::parse_native_project(legacy_links.dump());
    REQUIRE(parsed_legacy_links.value.has_value());
    for (const auto& measure : parsed_legacy_links.value->charts.front().measures) {
        CHECK(std::ranges::none_of(measure.notes, [](const auto& note) {
            return note.sound_channel_event.has_value();
        }));
        CHECK(std::ranges::none_of(measure.bgm_events, [](const auto& event) {
            return event.sound_channel_event.has_value();
        }));
    }
}

TEST_CASE("native projects round-trip quantization presets",
          "[unit][format][native-project][quantize-preset]") {
    const auto song = rich_bmson_song();
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value.has_value());
    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value.has_value());
    CHECK(parsed.value->quantization_presets == song.quantization_presets);
}

TEST_CASE("native projects persist SV recipes but accept older documents without them",
          "[unit][format][native-project][sv-recipe]") {
    auto song = rich_bmson_song();
    REQUIRE(wormedit::validate_document(song).empty());
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value.has_value());
    auto serialized = nlohmann::json::parse(*written.value);
    const auto& recipe_json = serialized["document"]["charts"][0]["sv_recipes"][0];
    CHECK(recipe_json.contains("range"));
    CHECK(recipe_json.contains("sampling"));
    CHECK_FALSE(recipe_json.contains("sampled_points"));
    CHECK_FALSE(recipe_json.contains("points"));

    auto legacy = serialized;
    legacy["document"]["charts"][0].erase("sv_recipes");
    const auto parsed_legacy = wormedit::parse_native_project(legacy.dump());
    REQUIRE(parsed_legacy.value.has_value());
    CHECK(parsed_legacy.value->charts.front().sv_recipes.empty());
    const auto migrated = wormedit::write_native_project(*parsed_legacy.value);
    REQUIRE(migrated.value.has_value());
    const auto migrated_json = nlohmann::json::parse(*migrated.value);
    CHECK(migrated_json["document"]["charts"][0]["sv_recipes"].empty());

    auto invalid_enum = serialized;
    invalid_enum["document"]["charts"][0]["sv_recipes"][0]["output"] = 255;
    const auto rejected = wormedit::parse_native_project(invalid_enum.dump());
    CHECK_FALSE(rejected.value.has_value());
    CHECK(has_code(rejected.diagnostics,
                   wormedit::native_project_diagnostic_code_t::invalid_document));

    auto oversized_count = serialized;
    oversized_count["document"]["charts"][0]["sv_recipes"][0]["sampling"]["fixed_point_count"] =
        std::uint64_t{1} << 40U;
    const auto rejected_count = wormedit::parse_native_project(oversized_count.dump());
    CHECK_FALSE(rejected_count.value.has_value());
    CHECK(has_code(rejected_count.diagnostics,
                   wormedit::native_project_diagnostic_code_t::malformed_json));
}

TEST_CASE("native project reads legacy storyboards without a structured model",
          "[unit][format][native-project][storyboard][compatibility]") {
    const auto song = rich_bmson_song();
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value.has_value());

    auto legacy_json = nlohmann::json::parse(*written.value);
    legacy_json["document"]["storyboards"][0].erase("model");
    const auto parsed = wormedit::parse_native_project(legacy_json.dump());
    REQUIRE(parsed.value.has_value());
    CHECK_FALSE(parsed.value->storyboards.front().model.has_value());
    CHECK(parsed.value->storyboards.front().retained_source_lines ==
          song.storyboards.front().retained_source_lines);

    const auto migrated = wormedit::write_native_project(*parsed.value);
    REQUIRE(migrated.value.has_value());
    const auto reparsed = wormedit::parse_native_project(*migrated.value);
    REQUIRE(reparsed.value.has_value());
    CHECK_FALSE(reparsed.value->storyboards.front().model.has_value());
    CHECK(reparsed.value->storyboards.front().retained_source_lines ==
          song.storyboards.front().retained_source_lines);
    const auto rewritten = wormedit::write_native_project(*reparsed.value);
    REQUIRE(rewritten.value.has_value());
    CHECK(*rewritten.value == *migrated.value);

    legacy_json["document"]["storyboards"][0]["future_field"] = true;
    const auto unknown = wormedit::parse_native_project(legacy_json.dump());
    CHECK_FALSE(unknown.value.has_value());
    CHECK(
        has_code(unknown.diagnostics, wormedit::native_project_diagnostic_code_t::malformed_json));

    legacy_json["document"]["storyboards"][0].erase("future_field");
    legacy_json["document"]["storyboards"][0].erase("name");
    const auto missing_required_field = wormedit::parse_native_project(legacy_json.dump());
    CHECK_FALSE(missing_required_field.value.has_value());
    CHECK(has_code(missing_required_field.diagnostics,
                   wormedit::native_project_diagnostic_code_t::malformed_json));
}

TEST_CASE("native storyboard models validate enums, paths, and loop depth",
          "[unit][format][native-project][storyboard][negative]") {
    const auto valid_song = rich_bmson_song();
    REQUIRE(valid_song.storyboards.front().model.has_value());

    auto invalid_opcode_song = valid_song;
    invalid_opcode_song.storyboards.front()
        .model->sprites.front()
        .nodes.front()
        .children.front()
        .children.front()
        .command.opcode = static_cast<wormedit::storyboard_opcode_t>(255);
    CHECK_FALSE(wormedit::validate_document(invalid_opcode_song).empty());
    const auto invalid_opcode_write = wormedit::write_native_project(invalid_opcode_song);
    CHECK_FALSE(invalid_opcode_write.value.has_value());
    CHECK(has_code(invalid_opcode_write.diagnostics,
                   wormedit::native_project_diagnostic_code_t::invalid_document));

    auto long_path_song = valid_song;
    long_path_song.storyboards.front().model->sprites.front().path.assign(4 * 1024 + 1, 'p');
    CHECK_FALSE(wormedit::validate_document(long_path_song).empty());
    const auto long_path_write = wormedit::write_native_project(long_path_song);
    CHECK_FALSE(long_path_write.value.has_value());
    CHECK(has_code(long_path_write.diagnostics,
                   wormedit::native_project_diagnostic_code_t::invalid_document));

    auto deep_song = valid_song;
    auto* destination = &deep_song.storyboards.front().model->sprites.front().nodes;
    for (std::size_t depth = 0; depth < 128; ++depth) {
        wormedit::storyboard_node_t loop;
        loop.kind = wormedit::storyboard_node_kind_t::loop;
        loop.loop_iteration_count = 1;
        destination->push_back(std::move(loop));
        destination = &destination->back().children;
    }
    wormedit::storyboard_node_t retained;
    retained.kind = wormedit::storyboard_node_kind_t::retained_line;
    retained.retained_line = "  _P,0,1,2,H";
    destination->push_back(std::move(retained));
    CHECK_FALSE(wormedit::validate_document(deep_song).empty());
    const auto deep_write = wormedit::write_native_project(deep_song);
    CHECK_FALSE(deep_write.value.has_value());
    CHECK(has_code(deep_write.diagnostics,
                   wormedit::native_project_diagnostic_code_t::invalid_document));
}

TEST_CASE("native project retains BMS source bytes and complete control trees",
          "[unit][format][native-project][bms]") {
    const auto source = read_binary(fixture_path("bms", "control-flow-fixed-values.bms"));
    wormedit::bms_parse_options_t options;
    options.lane_profile_id = "bme-7k-outside-scratch";
    const auto imported = wormedit::parse_bms_bytes(source, options);
    REQUIRE(imported.value.song.has_value());
    REQUIRE(imported.value.song->prepared_bms_programs.size() == 1);
    const auto written = wormedit::write_native_project(*imported.value.song);
    REQUIRE(written.value.has_value());
    const auto reparsed = wormedit::parse_native_project(*written.value);
    REQUIRE(reparsed.value.has_value());
    REQUIRE(reparsed.value->charts.empty());
    const auto& owner = *reparsed.value->prepared_bms_programs.front();
    CHECK(owner.prepared().program == imported.value.song->prepared_bms_programs.front()->prepared().program);
    REQUIRE(owner.prepared().source.original_bytes);
    CHECK(*owner.prepared().source.original_bytes == source);

    const auto rewritten = wormedit::write_native_project(*reparsed.value);
    REQUIRE(rewritten.value.has_value());
    CHECK(*rewritten.value == *written.value);
}

TEST_CASE("native project rejects malformed, unsupported, over-limit, and invalid payloads",
          "[unit][format][native-project][negative]") {
    const auto malformed = wormedit::parse_native_project("{");
    CHECK_FALSE(malformed.value.has_value());
    CHECK(has_code(malformed.diagnostics,
                   wormedit::native_project_diagnostic_code_t::malformed_json));

    const auto song = rich_bmson_song();
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value.has_value());

    auto unsupported_json = nlohmann::json::parse(*written.value);
    unsupported_json["format_version"] = 2;
    const auto unsupported = wormedit::parse_native_project(unsupported_json.dump());
    CHECK_FALSE(unsupported.value.has_value());
    CHECK(has_code(unsupported.diagnostics,
                   wormedit::native_project_diagnostic_code_t::unsupported_version));

    auto unsupported_document_json = nlohmann::json::parse(*written.value);
    unsupported_document_json["document"]["schema_version"] = wormedit::current_document_schema_version + 1;
    const auto unsupported_document =
        wormedit::parse_native_project(unsupported_document_json.dump());
    CHECK_FALSE(unsupported_document.value.has_value());
    CHECK(has_code(unsupported_document.diagnostics,
                   wormedit::native_project_diagnostic_code_t::unsupported_version));

    auto invalid_json = nlohmann::json::parse(*written.value);
    invalid_json["document"]["charts"][0]["source_family"] = 999;
    const auto invalid = wormedit::parse_native_project(invalid_json.dump());
    CHECK_FALSE(invalid.value.has_value());
    CHECK(has_code(invalid.diagnostics,
                   wormedit::native_project_diagnostic_code_t::invalid_document));

    auto invalid_storyboard_kind_json = nlohmann::json::parse(*written.value);
    invalid_storyboard_kind_json["document"]["storyboards"][0]["model"]["sprites"][0]["nodes"][0]
                                ["kind"] = 255;
    const auto invalid_storyboard_kind =
        wormedit::parse_native_project(invalid_storyboard_kind_json.dump());
    CHECK_FALSE(invalid_storyboard_kind.value.has_value());
    CHECK(has_code(invalid_storyboard_kind.diagnostics,
                   wormedit::native_project_diagnostic_code_t::invalid_document));

    auto invalid_storyboard_opcode_json = nlohmann::json::parse(*written.value);
    invalid_storyboard_opcode_json["document"]["storyboards"][0]["model"]["sprites"][0]["nodes"][0]
                                  ["children"][0]["children"][0]["command"]["opcode"] = 255;
    const auto invalid_storyboard_opcode =
        wormedit::parse_native_project(invalid_storyboard_opcode_json.dump());
    CHECK_FALSE(invalid_storyboard_opcode.value.has_value());
    CHECK(has_code(invalid_storyboard_opcode.diagnostics,
                   wormedit::native_project_diagnostic_code_t::invalid_document));

    auto integer_storyboard_position_json = nlohmann::json::parse(*written.value);
    integer_storyboard_position_json["document"]["storyboards"][0]["model"]["sprites"][0]["x"] =
        320;
    const auto integer_storyboard_position =
        wormedit::parse_native_project(integer_storyboard_position_json.dump());
    CHECK_FALSE(integer_storyboard_position.value.has_value());
    CHECK(has_code(integer_storyboard_position.diagnostics,
                   wormedit::native_project_diagnostic_code_t::malformed_json));

    auto integer_storyboard_value_json = nlohmann::json::parse(*written.value);
    integer_storyboard_value_json["document"]["storyboards"][0]["model"]["sprites"][0]["nodes"][0]
                                 ["children"][0]["children"][0]["command"]["from"][0] = 0;
    const auto integer_storyboard_value =
        wormedit::parse_native_project(integer_storyboard_value_json.dump());
    CHECK_FALSE(integer_storyboard_value.value.has_value());
    CHECK(has_code(integer_storyboard_value.diagnostics,
                   wormedit::native_project_diagnostic_code_t::malformed_json));

    auto oversized_storyboard_time_json = nlohmann::json::parse(*written.value);
    oversized_storyboard_time_json["document"]["storyboards"][0]["model"]["sprites"][0]["nodes"][0]
                                  ["children"][0]["children"][0]["command"]["start_time_ms"] =
                                      18'446'744'073'709'551'615ULL;
    const auto oversized_storyboard_time =
        wormedit::parse_native_project(oversized_storyboard_time_json.dump());
    CHECK_FALSE(oversized_storyboard_time.value.has_value());
    CHECK(has_code(oversized_storyboard_time.diagnostics,
                   wormedit::native_project_diagnostic_code_t::malformed_json));

    auto oversized_storyboard_path_json = nlohmann::json::parse(*written.value);
    oversized_storyboard_path_json["document"]["storyboards"][0]["model"]["sprites"][0]["path"] =
        std::string(4 * 1024 + 1, 'p');
    const auto oversized_storyboard_path =
        wormedit::parse_native_project(oversized_storyboard_path_json.dump());
    CHECK_FALSE(oversized_storyboard_path.value.has_value());
    CHECK(has_code(oversized_storyboard_path.diagnostics,
                   wormedit::native_project_diagnostic_code_t::invalid_document));

    auto fractional_integer_json = nlohmann::json::parse(*written.value);
    fractional_integer_json["document"]["schema_version"] = 1.5;
    const auto fractional_integer = wormedit::parse_native_project(fractional_integer_json.dump());
    CHECK_FALSE(fractional_integer.value.has_value());
    CHECK(has_code(fractional_integer.diagnostics,
                   wormedit::native_project_diagnostic_code_t::malformed_json));

    auto negative_id_json = nlohmann::json::parse(*written.value);
    negative_id_json["document"]["id"] = -1;
    const auto negative_id = wormedit::parse_native_project(negative_id_json.dump());
    CHECK_FALSE(negative_id.value.has_value());
    CHECK(has_code(negative_id.diagnostics,
                   wormedit::native_project_diagnostic_code_t::malformed_json));

    auto unknown_field_json = nlohmann::json::parse(*written.value);
    unknown_field_json["document"]["future_field"] = true;
    const auto unknown_field = wormedit::parse_native_project(unknown_field_json.dump());
    CHECK_FALSE(unknown_field.value.has_value());
    CHECK(has_code(unknown_field.diagnostics,
                   wormedit::native_project_diagnostic_code_t::malformed_json));

    auto unknown_envelope_field_json = nlohmann::json::parse(*written.value);
    unknown_envelope_field_json["future_envelope_field"] = true;
    const auto unknown_envelope_field =
        wormedit::parse_native_project(unknown_envelope_field_json.dump());
    CHECK_FALSE(unknown_envelope_field.value.has_value());
    CHECK(has_code(unknown_envelope_field.diagnostics,
                   wormedit::native_project_diagnostic_code_t::malformed_json));

    wormedit::native_project_limits_t byte_limit;
    byte_limit.maximum_source_bytes = written.value->size() - 1;
    const auto over_limit = wormedit::parse_native_project(*written.value, byte_limit);
    CHECK_FALSE(over_limit.value.has_value());
    CHECK(has_code(over_limit.diagnostics,
                   wormedit::native_project_diagnostic_code_t::resource_limit));

    wormedit::native_project_limits_t node_limit;
    node_limit.maximum_json_nodes = 4;
    const auto too_many_nodes = wormedit::parse_native_project(*written.value, node_limit);
    CHECK_FALSE(too_many_nodes.value.has_value());
    CHECK(has_code(too_many_nodes.diagnostics,
                   wormedit::native_project_diagnostic_code_t::resource_limit));

    wormedit::native_project_limits_t depth_limit;
    depth_limit.maximum_nesting_depth = 1;
    const auto deep_write = wormedit::write_native_project(song, depth_limit);
    CHECK_FALSE(deep_write.value.has_value());
    CHECK(has_code(deep_write.diagnostics,
                   wormedit::native_project_diagnostic_code_t::resource_limit));
}

TEST_CASE("native project rejects preset names with embedded null bytes",
          "[unit][format][native-project][quantize-preset][negative]") {
    auto song = rich_bmson_song();
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value.has_value());
    const std::string name("Grid\0hidden", 11);
    song.quantization_presets.front().name = name;
    CHECK_FALSE(wormedit::write_native_project(song).value.has_value());
    auto root = nlohmann::json::parse(*written.value);
    root["document"]["quantization_presets"][0]["name"] = name;
    CHECK_FALSE(wormedit::parse_native_project(root.dump()).value.has_value());
}

TEST_CASE("native project rejects duplicate or invalid quantization presets",
          "[unit][format][native-project][quantize-preset][negative]") {
    auto song = rich_bmson_song();
    song.quantization_presets.push_back(song.quantization_presets.front());
    const auto duplicate_write = wormedit::write_native_project(song);
    CHECK_FALSE(duplicate_write.value.has_value());

    const auto valid_write = wormedit::write_native_project(rich_bmson_song());
    REQUIRE(valid_write.value.has_value());
    auto duplicate_json = nlohmann::json::parse(*valid_write.value);
    auto& presets = duplicate_json["document"]["quantization_presets"];
    presets.push_back(presets.front());
    CHECK_FALSE(wormedit::parse_native_project(duplicate_json.dump()).value.has_value());

    auto valid = rich_bmson_song();
    valid.quantization_presets.front().divisions = 0;
    const auto invalid_write = wormedit::write_native_project(valid);
    CHECK_FALSE(invalid_write.value.has_value());
}

TEST_CASE("native projects store lane key colors, derive them for older files, and reject unknown values",
          "[unit][format][native-project][key-color]") {
    auto song = rich_bmson_song();
    auto& layout = song.charts.front().lane_layouts.front().layout;
    layout.profile_id = "bme-7k-outside-scratch";
    layout.lanes.front().key_color = wormedit::lane_key_color_t::black;
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value.has_value());
    const auto serialized = nlohmann::json::parse(*written.value);
    const auto& lanes_json =
        serialized["document"]["charts"][0]["lane_layouts"][0]["layout"]["lanes"];
    CHECK(lanes_json[0]["key_color"] == static_cast<int>(wormedit::lane_key_color_t::black));

    const auto round_trip = wormedit::parse_native_project(*written.value);
    REQUIRE(round_trip.value.has_value());
    CHECK(round_trip.value->charts.front().lane_layouts.front().layout.lanes.front().key_color ==
          wormedit::lane_key_color_t::black);

    auto legacy = serialized;
    for (auto& lane : legacy["document"]["charts"][0]["lane_layouts"][0]["layout"]["lanes"]) {
        lane.erase("key_color");
    }
    const auto parsed_legacy = wormedit::parse_native_project(legacy.dump());
    REQUIRE(parsed_legacy.value.has_value());
    const auto& derived = parsed_legacy.value->charts.front().lane_layouts.front().layout;
    CHECK(std::ranges::all_of(derived.lanes, [](const auto& lane) {
        return lane.key_color != wormedit::lane_key_color_t::pms_red;
    }));

    auto invalid = serialized;
    invalid["document"]["charts"][0]["lane_layouts"][0]["layout"]["lanes"][0]["key_color"] = 99;
    const auto rejected = wormedit::parse_native_project(invalid.dump());
    CHECK_FALSE(rejected.value.has_value());
}

TEST_CASE(
    "native projects repair old generic BMSON colors and scratch order but retain custom colors",
    "[unit][format][native-project][key-color]") {
    nlohmann::json legacy;
    for (const auto mode : {"beat-7k", "beat-14k"}) {
        auto source = std::string{R"({"version":"1.0.0","info":{"init_bpm":120,"mode_hint":")"};
        source += mode;
        source += R"("},"sound_channels":[]})";
        const auto imported =
            wormedit::parse_bmson_bytes(std::as_bytes(std::span{source.data(), source.size()}));
        require_bmson_condition(imported.value);
        const auto saved = wormedit::write_native_project(*imported.value);
        require_bmson_condition(saved.value);
        auto old_project = nlohmann::json::parse(*saved.value);
        auto& lanes_json =
            old_project["document"]["charts"][0]["lane_layouts"][0]["layout"]["lanes"];
        for (auto& lane : lanes_json) {
            const auto x = lane["id"].get<std::uint64_t>() - 100000;
            lane["display_order"] = x - 1;
            lane["key_color"] = static_cast<int>(wormedit::lane_key_color_t::generic);
        }
        std::vector<nlohmann::json> sorted_lanes(lanes_json.begin(), lanes_json.end());
        std::ranges::sort(sorted_lanes, {}, [](const auto& lane) {
            return lane["id"].template get<std::uint64_t>();
        });
        lanes_json = sorted_lanes;
        const auto repaired = wormedit::parse_native_project(old_project.dump());
        require_bmson_condition(repaired.value);
        const auto& layout = repaired.value->charts.front().lane_layouts.front().layout;
        constexpr std::uint32_t key_count = 7;
        require_bmson_condition(layout.lanes.size() == (mode == std::string_view{"beat-14k"} ? 16U : 8U));
        const auto scratch = std::ranges::find(layout.lanes, wormedit::lane_id_t{100008},
                                               &wormedit::lane_definition_t::id);
        require_bmson_condition(scratch != layout.lanes.end());
        check_bmson_condition(scratch->display_order == 0);
        check_bmson_condition(scratch->key_color == wormedit::lane_key_color_t::scratch);
        for (std::uint32_t index = 0; index < key_count; ++index) {
            const auto lane = std::ranges::find(layout.lanes, wormedit::lane_id_t{100001 + index},
                                                &wormedit::lane_definition_t::id);
            require_bmson_condition(lane != layout.lanes.end());
            check_bmson_condition(lane->display_order == index + 1);
            check_bmson_condition(lane->key_color == (index % 2 == 0 ? wormedit::lane_key_color_t::white
                                                     : wormedit::lane_key_color_t::black));
        }
        if (mode == std::string_view{"beat-14k"}) {
            const auto right_key = std::ranges::find(layout.lanes, wormedit::lane_id_t{100009},
                                                     &wormedit::lane_definition_t::id);
            const auto right_scratch = std::ranges::find(layout.lanes, wormedit::lane_id_t{100016},
                                                         &wormedit::lane_definition_t::id);
            require_bmson_condition(right_key != layout.lanes.end());
            require_bmson_condition(right_scratch != layout.lanes.end());
            check_bmson_condition(right_key->display_order == 8);
            check_bmson_condition(right_scratch->display_order == 15);
            check_bmson_condition(right_key->key_color == wormedit::lane_key_color_t::white);
        } else {
            legacy = std::move(old_project);
        }
    }

    auto authored = legacy;
    for (auto& lane : authored["document"]["charts"][0]["lane_layouts"][0]["layout"]["lanes"]) {
        if (lane["id"] == 100001) {
            lane["key_color"] = static_cast<int>(wormedit::lane_key_color_t::pms_red);
            break;
        }
    }
    const auto retained = wormedit::parse_native_project(authored.dump());
    require_bmson_condition(retained.value);
    const auto& retained_layout = retained.value->charts.front().lane_layouts.front().layout;
    const auto retained_scratch = std::ranges::find(
        retained_layout.lanes, wormedit::lane_id_t{100008}, &wormedit::lane_definition_t::id);
    const auto authored_color = std::ranges::find(
        retained_layout.lanes, wormedit::lane_id_t{100001}, &wormedit::lane_definition_t::id);
    const auto generic_color = std::ranges::find(retained_layout.lanes, wormedit::lane_id_t{100002},
                                                 &wormedit::lane_definition_t::id);
    require_bmson_condition(retained_scratch != retained_layout.lanes.end());
    require_bmson_condition(authored_color != retained_layout.lanes.end());
    require_bmson_condition(generic_color != retained_layout.lanes.end());
    check_bmson_condition(retained_scratch->display_order == 7);
    check_bmson_condition(authored_color->key_color == wormedit::lane_key_color_t::pms_red);
    check_bmson_condition(generic_color->key_color == wormedit::lane_key_color_t::generic);
}

TEST_CASE("native projects round-trip Lua expression recipes",
          "[unit][format][native-project][sv-recipe]") {
    auto song = rich_bmson_song();
    auto& recipe = song.charts.front().sv_recipes.front();
    recipe.curve = wormedit::sv_recipe_curve_t::lua_expression;
    recipe.expression_source = "return 1 + 0.5 * math.sin(t * math.pi)";
    REQUIRE(wormedit::validate_document(song).empty());
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value.has_value());
    auto serialized = nlohmann::json::parse(*written.value);
    CHECK(serialized["document"]["charts"][0]["sv_recipes"][0]["expression_source"] ==
          recipe.expression_source);

    const auto reparsed = wormedit::parse_native_project(*written.value);
    REQUIRE(reparsed.value.has_value());
    const auto& loaded = reparsed.value->charts.front().sv_recipes.front();
    CHECK(loaded.curve == wormedit::sv_recipe_curve_t::lua_expression);
    CHECK(loaded.expression_source == recipe.expression_source);
}

TEST_CASE("native BMSON color repair preserves authored lane order", "[unit][format][native-project][key-color]") {
    const std::string source = R"({"version":"1.0.0","info":{"init_bpm":120,
        "mode_hint":"beat-5k"},"sound_channels":[]})";
    const auto imported = wormedit::parse_bmson_bytes(std::as_bytes(std::span{source.data(), source.size()}));
    require_bmson_condition(imported.value);
    const auto saved = wormedit::write_native_project(*imported.value);
    require_bmson_condition(saved.value);
    auto project = nlohmann::json::parse(*saved.value);
    auto& lanes = project["document"]["charts"][0]["lane_layouts"][0]["layout"]["lanes"];
    for (auto& lane : lanes) lane["key_color"] = static_cast<int>(wormedit::lane_key_color_t::generic);
    lanes[0]["display_order"] = 77;
    const auto reopened = wormedit::parse_native_project(project.dump());
    require_bmson_condition(reopened.value);
    check_bmson_condition(reopened.value->charts.front().lane_layouts.front().layout.lanes[0].display_order == 77);
}

TEST_CASE("native project rejects malformed UTF-8 preset names", "[unit][format][native-project][negative]") {
    auto song = rich_bmson_song();
    song.quantization_presets.front().name = "\xc0\x80";
    CHECK_FALSE(wormedit::write_native_project(song).value.has_value());
}

namespace {

auto has_warning_native_codec_outcomes() -> bool {
    const wormedit::native_project_diagnostic_t warning{wormedit::diagnostic_severity_t::warning,
        wormedit::native_project_diagnostic_code_t::invalid_document, "warning", "$.document"};
    wormedit::native_project_write_outcome_t written{.value = std::string{"bytes"}, .diagnostics = {warning}};
    wormedit::native_project_parse_outcome_t parsed{.diagnostics = {warning}};
    if (!written.ok() || !parsed.ok()) return false;
    const auto raw_write = std::move(written);
    const auto raw_parse = std::move(parsed);
    return raw_write.value.has_value() && raw_write.ok() && !raw_parse.value &&
        raw_parse.ok() && raw_write.diagnostics.size() == 1 && raw_parse.diagnostics.size() == 1 &&
        raw_write.diagnostics.front().message == "warning" && raw_parse.diagnostics.front().location == "$.document";
}

} // namespace

TEST_CASE("native-codec outcomes retain warning severity independently of payload presence", "[core][native-project][results]") {
    CHECK(has_warning_native_codec_outcomes());
}

TEST_CASE("Native project settings round trip without application player settings", "[formats][native_project][project-settings]") {
    auto song = rich_bmson_song();
    song.settings = {.default_snap = 12, .audio_asset_directory = "media/audio",
        .visual_asset_directory = "media/images"};
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value);
    CHECK(written.value->find("preferred_external_player") == std::string::npos);
    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value);
    CHECK(parsed.value->settings == song.settings);
}

TEST_CASE("Native project settings reject invalid snap and unsafe asset directories", "[formats][native_project][project-settings]") {
    const auto written = wormedit::write_native_project(rich_bmson_song());
    REQUIRE(written.value);
    auto json = nlohmann::json::parse(*written.value);
    json["document"]["project_settings"]["default_snap"] = 4294967296ULL;
    CHECK_FALSE(wormedit::parse_native_project(json.dump()).value);
    json["document"]["project_settings"] = {{"audio_asset_directory", "../outside"}};
    CHECK_FALSE(wormedit::parse_native_project(json.dump()).value);
}

TEST_CASE("native projects retain ordered recipe stages and migrate empty pipelines", "[unit][format][native-project][postprocess]") {
    auto song = rich_bmson_song();
    auto& recipe = song.charts.front().sv_recipes.front();
    recipe.postprocess = {{.kind = wormedit::sv_recipe_postprocess_kind_t::multiply, .value = {2, 1}},
        {.kind = wormedit::sv_recipe_postprocess_kind_t::normalize}};
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value);
    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value);
    CHECK(parsed.value->charts.front().sv_recipes.front().postprocess == recipe.postprocess);
    auto legacy = nlohmann::json::parse(*written.value);
    legacy["document"]["schema_version"] = std::uint64_t{10};
    for (auto& chart : legacy["document"]["charts"])
        for (auto& stored : chart["sv_recipes"]) stored.erase("postprocess");
    const auto migrated = wormedit::parse_native_project(legacy.dump());
    REQUIRE(migrated.value);
    CHECK(migrated.value->charts.front().sv_recipes.front().postprocess.empty());
}

namespace {

auto reopen_linked_native(const std::filesystem::path& path) -> wormedit::song_document_t {
    const auto bytes = read_binary(path);
    const auto parsed = wormedit::parse_native_project(std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value);
    return *parsed.value;
}

void check_reopened_link_override(const wormedit::test::timing_links_fixture_t& fixture,
    const wormedit::timing_links_t& links) {
    CHECK(fixture.target().timing_links == links);
    CHECK(fixture.source().bpms.front().beats_per_minute == wormedit::signed_rational_t{150, 1});
    CHECK(fixture.target().bpms.front().beats_per_minute == wormedit::signed_rational_t{160, 1});
}

} // namespace

TEST_CASE("Native file publication reopens local timing overrides with their current designated source", "[format][native-project][timing-links]") {
    auto fixture = wormedit::test::timing_links_fixture_t::from();
    REQUIRE(fixture.set_bpm(fixture.source_id, {150, 1}).applied);
    REQUIRE(fixture.set_bpm(fixture.target_id, {160, 1}).applied);
    const auto links = fixture.target().timing_links;
    auto directory = wormedit::test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto path = directory->path() / "linked.wormedit";
    REQUIRE(wormedit::create_native_project_file(path, fixture.history.document).value);
    fixture.history = wormedit::document_history_t::from(reopen_linked_native(path));
    check_reopened_link_override(fixture, links);
    REQUIRE(fixture.relink().applied);
    CHECK(fixture.target().bpms.front().beats_per_minute == wormedit::signed_rational_t{150, 1});
}

TEST_CASE("Invalid timing-link publication preserves the existing native file and live links", "[format][native-project][timing-links]") {
    auto fixture = wormedit::test::timing_links_fixture_t::from();
    auto directory = wormedit::test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto path = directory->path() / "linked.wormedit";
    REQUIRE(wormedit::create_native_project_file(path, fixture.history.document).value);
    const auto before = read_binary(path);
    auto invalid = fixture.history.document;
    invalid.find_chart(fixture.target_id)->timing_links.value(wormedit::timing_category_t::bpm)->source = wormedit::chart_id_t{99999};
    CHECK_FALSE(wormedit::create_native_project_file(path, invalid).value);
    CHECK(read_binary(path) == before);
    CHECK(fixture.target().timing_links.value(wormedit::timing_category_t::bpm)->source == fixture.source_id);
}
