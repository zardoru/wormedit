#include "formats/bms_program_import_internal.h"
#include "formats/native_project_migrations.h"
#include "native_project_test_fixture.h"

#include <wormedit/core/semantic_layer_editor.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit::native_project_test;

namespace {

struct export_parity_result_t {
    bool matches{};
    std::string diagnostic;
};

auto bms_layer_export_matches() -> export_parity_result_t {
    const auto bytes = read_binary(fixture_path("bms", "bgm-columns-per-measure.bms"));
    auto imported = wormedit::parse_bms_bytes(bytes, {.lane_profile_id = "bms-5k-outside-scratch"});
    if (!imported.value.song) return {.diagnostic = "BMS fixture did not parse"};
    const wormedit::bms_write_options_t normalized{
        .lane_profile_id = "bms-5k-outside-scratch", .output_encoding = wormedit::text_encoding_t::utf8};
    const auto plain = wormedit::write_bms(*imported.value.song, normalized);
    auto history = wormedit::document_history_t::from(*imported.value.song);
    const auto id = history.document.read_charts().front()->id;
    const auto layer = wormedit::apply_semantic_layer_edit(history,
        wormedit::insert_edit_t<wormedit::semantic_layer_edit_value_t>{.chart = id, .value = {.name = "BGM"}});
    if (!layer) return {.diagnostic = "Could not create the scoped BGM layer"};
    const auto layer_id = history.document.read_charts().front()->semantic_layers.front().id;
    std::vector<wormedit::object_id_t> events;
    for (const auto& measure : history.document.read_charts().front()->measures)
        for (const auto& event : measure.bgm_events) events.push_back(event.id);
    const auto membership = wormedit::apply_semantic_layer_edit(history,
        wormedit::semantic_layer_membership_edit_t{.chart = id, .layer = layer_id, .bgm_events = events});
    if (!membership) return {.diagnostic = "Could not assign the scoped BGM layer"};
    const auto tagged = wormedit::write_bms(history.document, normalized);
    if (!plain.value || !tagged.value) {
        const auto& diagnostics = plain.value ? tagged.diagnostics : plain.diagnostics;
        return {.diagnostic = diagnostics.empty() ? "BMS writer returned no output"
                                                   : diagnostics.front().message};
    }
    return {.matches = *plain.value == *tagged.value};
}

auto bmson_layer_export_matches() -> export_parity_result_t {
    const auto bytes = read_binary(fixture_path("bmson", "slicing-and-mixed-sounds.bmson"));
    auto imported = wormedit::parse_bmson_bytes(bytes);
    if (!imported.value) return {.diagnostic = "BMSON fixture did not parse"};
    if (!prepare_bgm_event(*imported.value, false))
        return {.diagnostic = "BMSON fixture has no usable BGM event"};
    auto layered = *imported.value;
    if (!prepare_bgm_event(layered, true))
        return {.diagnostic = "Could not assign the BGM semantic layer"};
    const auto plain = wormedit::write_bmson(*imported.value);
    const auto tagged = wormedit::write_bmson(layered);
    if (!plain.value || !tagged.value) {
        const auto& diagnostics = plain.value ? tagged.diagnostics : plain.diagnostics;
        return {.diagnostic = diagnostics.empty() ? "BMSON writer returned no output"
                                                   : diagnostics.front().message};
    }
    return {.matches = *plain.value == *tagged.value};
}

auto empty_group_schema_keeps_previous_bytes() -> bool {
    const auto song = rich_bmson_song();
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value);
    CHECK(written.value->find("sound_groups") == std::string::npos);
    CHECK(written.value->find("sound_group\"") == std::string::npos);
    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value);
    const auto rewritten = wormedit::write_native_project(*parsed.value);
    REQUIRE(rewritten.value);
    CHECK(*rewritten.value == *written.value);
    return true;
}

auto populated_sound_group_round_trips() -> bool {
    auto song = rich_bmson_song();
    const auto sound = std::ranges::find_if(song.resources, [](const auto& resource) {
        return std::ranges::find(resource.roles, wormedit::resource_role_t::sample) !=
               resource.roles.end();
    });
    REQUIRE(sound != song.resources.end());
    song.sound_groups = {{.id = wormedit::sound_group_id_t{700}, .name = "Percussion"}};
    sound->sound_group = wormedit::sound_group_id_t{700};
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value);
    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value);
    CHECK(parsed.value->sound_groups == song.sound_groups);
    const auto parsed_sound = std::ranges::find_if(parsed.value->resources,
        [](const auto& resource) {
            return std::ranges::find(resource.roles, wormedit::resource_role_t::sample) !=
                   resource.roles.end();
        });
    REQUIRE(parsed_sound != parsed.value->resources.end());
    CHECK(parsed_sound->sound_group == wormedit::sound_group_id_t{700});
    return true;
}

auto make_explicit_stem_song() -> wormedit::song_document_t {
    auto song = rich_bmson_song();
    if (song.charts.empty() || song.charts.front().sound_channels.empty()) return {};
    auto& chart = song.charts.front();
    chart.metadata.name = "Chart";
    chart.bgm_source_lanes.clear();
    chart.bgm_source_lanes.push_back({.id = wormedit::object_id_t{880001},
        .name = "Stem lane", .source_order = 0,
        .stem_channel = chart.sound_channels.front().id});
    chart.bgm_source_lanes.push_back({.id = wormedit::object_id_t{880002},
        .name = "Packed column", .source_order = 1});

    auto empty = chart.sound_channels.front();
    empty.id = wormedit::object_id_t{880003};
    empty.name = "Empty stem";
    empty.events.clear();
    chart.sound_channels.push_back(std::move(empty));
    chart.bgm_source_lanes.push_back({.id = wormedit::object_id_t{880004},
        .name = "Empty stem lane", .source_order = 2,
        .stem_channel = chart.sound_channels.back().id});
    for (auto& measure : chart.measures)
        for (auto& event : measure.bgm_events)
            event.source_lane = chart.bgm_source_lanes[1].id;
    return song;
}

auto restore_legacy_channel_lanes(wormedit::chart_document_t& chart) -> void {
    std::map<std::uint64_t, wormedit::object_id_t> lane_by_event;
    chart.bgm_source_lanes.clear();
    for (std::size_t index = 0; index < chart.sound_channels.size(); ++index) {
        const auto& channel = chart.sound_channels[index];
        const auto lane = wormedit::object_id_t{1000000 + index};
        chart.bgm_source_lanes.push_back({.id = lane, .name = channel.name,
                                        .source_order = index, .stem_channel = channel.id});
        for (const auto& event : channel.events) lane_by_event.emplace(event.id.value, lane);
    }
    for (auto& measure : chart.measures) {
        for (auto& event : measure.bgm_events) {
            if (event.sound_channel_event)
                event.source_lane = lane_by_event.at(event.sound_channel_event->value);
        }
    }
}

auto unclassified_bmson_song() -> wormedit::song_document_t {
    auto song = rich_bmson_song();
    for (auto& resource : song.resources) resource.sound_kind = wormedit::sound_kind_t::unspecified;
    return song;
}

auto schema4_stem_lanes_migrate_by_source_order() -> bool {
    auto song = rich_bmson_song();
    if (song.charts.empty() || song.charts.front().sound_channels.size() < 2) return false;
    restore_legacy_channel_lanes(song.charts.front());
    const auto written = wormedit::write_native_project(song);
    if (!written.value) return false;
    auto root = nlohmann::json::parse(*written.value);
    auto& chart = root["document"]["charts"][0];
    auto& lanes = chart["bgm_source_lanes"];
    const auto& channels = chart["sound_channels"];
    if (lanes.size() > channels.size()) return false;
    std::vector<nlohmann::json> old_lanes(lanes.begin(), lanes.end());
    for (std::size_t index = 0; index < lanes.size(); ++index) {
        lanes[index]["source_order"] = lanes.size() - index - 1;
        lanes[index].erase("stem_channel");
    }
    root["document"]["schema_version"] = 4;
    const auto migrated = wormedit::parse_native_project(root.dump());
    if (!migrated.value || migrated.value->charts.front().bgm_source_lanes.size() != lanes.size())
        return false;
    const auto& result = migrated.value->charts.front();
    for (std::size_t index = 0; index < lanes.size(); ++index) {
        const auto order = lanes[index]["source_order"].get<std::size_t>();
        const auto& actual = result.bgm_source_lanes[index];
        if (actual.id.value != old_lanes[index]["id"].get<std::uint64_t>() ||
            actual.name != old_lanes[index]["name"].get<std::string>() ||
            actual.source_order != order || !actual.stem_channel ||
            actual.stem_channel->value != channels[order]["id"].get<std::uint64_t>()) return false;
    }
    return true;
}

auto bms_schema4_migration_keeps_unlinked_lanes() -> bool {
    const std::string source = "#TITLE lanes\n#BPM 120\n#WAV01 a.wav\n#00001:01\n";
    const auto imported = wormedit::parse_bms_legacy_witness(
        std::as_bytes(std::span{source.data(), source.size()}));
    if (!imported.value.song || imported.value.song->charts.empty()) return false;
    const auto written = wormedit::write_native_project(*imported.value.song);
    if (!written.value) return false;
    auto root = nlohmann::json::parse(*written.value);
    auto& chart = root["document"]["charts"][0];
    for (auto& lane : chart["bgm_source_lanes"]) lane.erase("stem_channel");
    root["document"]["schema_version"] = 4;
    const auto migrated = decode_native_schema(root.dump());
    if (!migrated.value) return false;
    const auto& before = imported.value.song->charts.front().bgm_source_lanes;
    const auto& after = migrated.value->charts.front().bgm_source_lanes;
    if (before.size() != after.size()) return false;
    for (std::size_t index = 0; index < before.size(); ++index)
        if (before[index].id != after[index].id || before[index].name != after[index].name ||
            before[index].source_order != after[index].source_order || after[index].stem_channel)
            return false;
    return migrated.value->charts.front().source_family == wormedit::format_family_t::bms;
}

auto invalid_stem_links_are_named_and_rejected() -> bool {
    const auto song = make_explicit_stem_song();
    const auto written = wormedit::write_native_project(song);
    if (!written.value) return false;
    auto root = nlohmann::json::parse(*written.value);
    auto& lanes = root["document"]["charts"][0]["bgm_source_lanes"];
    lanes[0]["stem_channel"] = std::uint64_t{999999999};
    const auto missing = wormedit::parse_native_project(root.dump());
    if (missing.value || missing.diagnostics.empty()) return false;
    const auto names_missing = std::ranges::any_of(missing.diagnostics, [](const auto& diagnostic) {
        return diagnostic.message.find("Stem lane") != std::string::npos &&
               diagnostic.message.find("Chart") != std::string::npos;
    });
    if (!names_missing) return false;

    root = nlohmann::json::parse(*written.value);
    root["document"]["charts"][0]["bgm_source_lanes"][1]["stem_channel"] =
        root["document"]["charts"][0]["bgm_source_lanes"][0]["stem_channel"];
    const auto ambiguous = wormedit::parse_native_project(root.dump());
    return !ambiguous.value && !ambiguous.diagnostics.empty() &&
        std::ranges::any_of(ambiguous.diagnostics, [](const auto& diagnostic) {
            return diagnostic.message.find("Packed column") != std::string::npos &&
                   diagnostic.message.find("Chart") != std::string::npos;
        });
}

auto explicit_stem_round_trip_is_lossless() -> bool {
    const auto song = make_explicit_stem_song();
    if (song.charts.empty() || !wormedit::validate_document(song).empty()) return false;
    const auto written = wormedit::write_native_project(song);
    if (!written.value) return false;
    const auto json = nlohmann::json::parse(*written.value);
    const auto& lanes = json["document"]["charts"][0]["bgm_source_lanes"];
    if (json["document"]["schema_version"] != wormedit::current_document_schema_version || lanes.size() != 3 ||
        !lanes[0].contains("stem_channel") || lanes[1].contains("stem_channel") ||
        !lanes[2].contains("stem_channel"))
        return false;
    const auto parsed = wormedit::parse_native_project(*written.value);
    if (!parsed.value || parsed.value->charts.empty()) return false;
    const auto& actual = parsed.value->charts.front();
    if (actual.sound_channels.size() != song.charts.front().sound_channels.size() ||
        !actual.sound_channels.back().events.empty() || actual.bgm_source_lanes.size() != 3)
        return false;
    if (actual.bgm_source_lanes[0].stem_channel != actual.sound_channels.front().id ||
        actual.bgm_source_lanes[1].stem_channel ||
        actual.bgm_source_lanes[2].stem_channel != actual.sound_channels.back().id) return false;
    const auto rewritten = wormedit::write_native_project(*parsed.value);
    return rewritten.value && *rewritten.value == *written.value;
}

} // namespace

TEST_CASE("native schema 6 preserves BGM tails and upgrades absent legacy ends",
          "[unit][format][native-project][migration]") {
    auto song = rich_bmson_song();
    require_bmson_condition(prepare_bgm_event(song, false));
    auto& event = song.charts.front().measures.front().bgm_events.front();
    event.end = wormedit::local_position_t{song.charts.front().measures.front().id, 1};
    const auto written = wormedit::write_native_project(song);
    require_bmson_condition(written.value.has_value());
    auto root = nlohmann::json::parse(*written.value);
    check_bmson_condition(root["document"]["schema_version"] == wormedit::current_document_schema_version);
    require_bmson_condition(root["document"]["charts"][0]["measures"][0]["bgm_events"][0]["end"]
                                .is_object());
    const auto parsed = wormedit::parse_native_project(root.dump());
    require_bmson_condition(parsed.value.has_value());
    check_bmson_condition(parsed.value->charts.front().measures.front().bgm_events.front().end ==
                          event.end);

    auto absent = root;
    absent["document"]["charts"][0]["measures"][0]["bgm_events"][0].erase("end");
    const auto parsed_absent = wormedit::parse_native_project(absent.dump());
    require_bmson_condition(parsed_absent.value.has_value());
    check_bmson_condition(!parsed_absent.value->charts.front().measures.front().bgm_events.front().end);

    auto legacy = root;
    legacy["document"]["schema_version"] = 5;
    legacy["document"]["charts"][0]["measures"][0]["bgm_events"][0].erase("end");
    const auto upgraded = wormedit::parse_native_project(legacy.dump());
    require_bmson_condition(upgraded.value.has_value());
    check_bmson_condition(upgraded.value->schema_version == wormedit::current_document_schema_version);
    check_bmson_condition(!upgraded.value->charts.front().measures.front().bgm_events.front().end);

    auto legacy_with_end = root;
    legacy_with_end["document"]["schema_version"] = 5;
    const auto upgraded_with_end = wormedit::parse_native_project(legacy_with_end.dump());
    require_bmson_condition(upgraded_with_end.value.has_value());
    check_bmson_condition(upgraded_with_end.value->charts.front().measures.front().bgm_events.front().end ==
                          event.end);

    auto malformed = root;
    malformed["document"]["charts"][0]["measures"][0]["bgm_events"][0]["end"] =
        {{"measure", "bad"}, {"row", 1}};
    check_bmson_condition(!wormedit::parse_native_project(malformed.dump()).value);
    auto unknown = root;
    unknown["document"]["charts"][0]["measures"][0]["bgm_events"][0]["unrecognized"] = true;
    check_bmson_condition(!wormedit::parse_native_project(unknown.dump()).value);
    auto nonpositive = root;
    nonpositive["document"]["charts"][0]["measures"][0]["bgm_events"][0]["end"] =
        root["document"]["charts"][0]["measures"][0]["bgm_events"][0]["position"];
    check_bmson_condition(!wormedit::parse_native_project(nonpositive.dump()).value);
    auto outside = root;
    outside["document"]["charts"][0]["measures"][0]["bgm_events"][0]["end"]["measure"] =
        9'999'999;
    check_bmson_condition(!wormedit::parse_native_project(outside.dump()).value);
    auto row_outside = root;
    row_outside["document"]["charts"][0]["measures"][0]["bgm_events"][0]["end"]["row"] =
        9'999'999;
    check_bmson_condition(!wormedit::parse_native_project(row_outside.dump()).value);
    auto earlier = root;
    earlier["document"]["charts"][0]["measures"][0]["bgm_events"][0]["end"]["row"] = 0;
    check_bmson_condition(!wormedit::parse_native_project(earlier.dump()).value);
}

TEST_CASE("native projects round-trip explicit stem and packed lanes, including empty stems",
          "[unit][format][native-project][bmson-stems]") {
    check_bmson_condition(explicit_stem_round_trip_is_lossless());
}

TEST_CASE("native schema four links BMSON lanes by source order and leaves BMS lanes packed",
          "[unit][format][native-project][migration][bmson-stems]") {
    CHECK(schema4_stem_lanes_migrate_by_source_order());
    CHECK(bms_schema4_migration_keeps_unlinked_lanes());
}

TEST_CASE("native projects reject missing and ambiguous explicit stem links",
          "[unit][format][native-project][bmson-stems][negative]") {
    CHECK(invalid_stem_links_are_named_and_rejected());
}

TEST_CASE("BMS and BMSON exporters ignore BGM semantic layer membership",
          "[unit][format][semantic-layer][export]") {
    const auto bms = bms_layer_export_matches();
    INFO(bms.diagnostic);
    CHECK(bms.matches);
    const auto bmson = bmson_layer_export_matches();
    INFO(bmson.diagnostic);
    CHECK(bmson.matches);
}

TEST_CASE("native projects round-trip flat sound groups without changing empty-group files",
          "[unit][format][native-project][sound-groups]") {
    CHECK(empty_group_schema_keeps_previous_bytes());
    CHECK(populated_sound_group_round_trips());
}

namespace {

// A project as saved before BGM columns: one lane per `#mmm01` line, plus a
// sound-less event for a `00` slot.
auto legacy_bgm_song() -> wormedit::song_document_t {
    constexpr std::string_view source =
        "#PLAYER 1\n#TITLE Legacy BGM\n#BPM 120\n#WAV01 a.wav\n#WAV02 b.wav\n"
        "#00001:0100\n#00001:0002\n#00101:01\n";
    const auto bytes = std::vector<std::byte>(
        reinterpret_cast<const std::byte*>(source.data()),
        reinterpret_cast<const std::byte*>(source.data()) + source.size());
    auto parsed = wormedit::parse_bms_legacy_witness(bytes, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(parsed.value.song.has_value());
    auto song = std::move(*parsed.value.song);
    auto& chart = song.charts.front();
    REQUIRE(chart.bgm_source_lanes.size() == 2);
    chart.bgm_source_lanes[0].name = "BGM source #00001 (line 6)";
    chart.bgm_source_lanes[1].name = "BGM source #00001 (line 7)";
    const auto third = wormedit::object_id_t{9001};
    chart.bgm_source_lanes.push_back(
        {.id = third, .name = "BGM source #00101 (line 8)", .source_order = 7});
    chart.measures[1].bgm_events.front().source_lane = third;
    auto zero = chart.measures[0].bgm_events.front();
    zero.id = wormedit::object_id_t{9002};
    zero.sound.reset();
    zero.position.row = chart.divisions_per_standard_measure / 2;
    zero.structural_slot = 1;
    zero.provenance.source_field = "01 slot 1 object 00";
    chart.measures[0].bgm_events.push_back(zero);
    return song;
}

} // namespace

TEST_CASE("native projects saved with per-line BGM lanes and 00 events load as columns",
          "[unit][format][native-project][bgm-columns]") {
    const auto written = wormedit::write_native_project(legacy_bgm_song());
    REQUIRE(written.value.has_value());
    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value.has_value());
    const auto& chart = *parsed.value->read_charts().front();

    REQUIRE(chart.bgm_source_lanes.size() == 2);
    CHECK(chart.bgm_source_lanes[0].name == "BGM 1");
    CHECK(chart.bgm_source_lanes[1].name == "BGM 2");
    CHECK(chart.bgm_source_lanes[0].source_order < chart.bgm_source_lanes[1].source_order);
    REQUIRE(chart.measures[0].bgm_events.size() == 2);
    CHECK(std::ranges::none_of(chart.measures[0].bgm_events,
                               [](const auto& event) { return !event.sound.has_value(); }));
    REQUIRE(chart.measures[1].bgm_events.size() == 1);
    // The measure's only line starts again at column 1.
    CHECK(chart.measures[1].bgm_events.front().source_lane == chart.bgm_source_lanes[0].id);
    CHECK(chart.measures[0].bgm_events[1].source_lane == chart.bgm_source_lanes[1].id);

    auto again = *parsed.value;
    CHECK_FALSE(wormedit::native_project_internal::normalize_legacy_bms_bgm(again));
}

TEST_CASE("current BGM columns and non-BMS lanes pass through the load repair untouched",
          "[unit][format][native-project][bgm-columns]") {
    auto song = rich_bmson_song();
    const auto before = song.charts.front().bgm_source_lanes;
    CHECK_FALSE(wormedit::native_project_internal::normalize_legacy_bms_bgm(song));
    CHECK(song.charts.front().bgm_source_lanes.size() == before.size());
}

TEST_CASE("legacy BMS zero-slot normalization retains end-bearing events",
          "[unit][format][native-project][bgm-columns]") {
    auto song = legacy_bgm_song();
    auto& events = song.charts.front().measures.front().bgm_events;
    auto zero = std::ranges::find(events, wormedit::object_id_t{9002},
                                  &wormedit::bgm_event_t::id);
    REQUIRE(zero != events.end());
    const auto tail = wormedit::local_position_t{zero->position.measure,
                                                  zero->position.row + 1};
    zero->end = tail;
    CHECK(wormedit::native_project_internal::normalize_legacy_bms_bgm(song));
    const auto& normalized = song.charts.front().measures.front().bgm_events;
    const auto retained = std::ranges::find(normalized, wormedit::object_id_t{9002},
                                             &wormedit::bgm_event_t::id);
    REQUIRE(retained != normalized.end());
    CHECK_FALSE(retained->sound);
    CHECK(retained->end == tail);
}

TEST_CASE("native projects persist sound kind and tags only when set",
          "[unit][format][native-project][sounds]") {
    auto song = unclassified_bmson_song();
    REQUIRE_FALSE(song.resources.empty());
    const auto plain = wormedit::write_native_project(song);
    REQUIRE(plain.value.has_value());
    CHECK(plain.value->find("\"sound_kind\"") == std::string::npos);
    CHECK(plain.value->find("\"tags\"") == std::string::npos);
    const auto legacy = wormedit::parse_native_project(*plain.value);
    REQUIRE(legacy.value.has_value());
    CHECK(legacy.value->resources.front().sound_kind == wormedit::sound_kind_t::unspecified);
    CHECK(legacy.value->resources.front().tags.empty());

    song.resources.front().sound_kind = wormedit::sound_kind_t::stem;
    song.resources.front().tags = {"drums", "Loop"};
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value.has_value());
    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value.has_value());
    CHECK(parsed.value->resources.front().sound_kind == wormedit::sound_kind_t::stem);
    CHECK(parsed.value->resources.front().tags == std::vector<std::string>{"drums", "Loop"});
    CHECK(*wormedit::write_native_project(*parsed.value).value == *written.value);
}

TEST_CASE("native projects persist chart sound layer defaults only when set",
          "[unit][format][native-project][sounds]") {
    auto song = rich_bmson_song();
    REQUIRE_FALSE(song.resources.empty());
    auto& chart = song.charts.front();
    chart.semantic_layers.push_back({.id = wormedit::layer_id_t{700}, .name = "Vocal"});
    chart.semantic_layers.push_back({.id = wormedit::layer_id_t{800}, .name = "Drums"});
    const auto plain = wormedit::write_native_project(song);
    REQUIRE(plain.value.has_value());
    CHECK(plain.value->find("\"sound_layer_defaults\"") == std::string::npos);
    const auto legacy = wormedit::parse_native_project(*plain.value);
    REQUIRE(legacy.value.has_value());
    CHECK(legacy.value->charts.front().sound_layer_defaults.empty());

    chart.sound_layer_defaults = {{.resource = song.resources.front().id,
                                   .layers = {wormedit::layer_id_t{800}, wormedit::layer_id_t{700}}}};
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value.has_value());
    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value.has_value());
    CHECK(parsed.value->charts.front().sound_layer_defaults == chart.sound_layer_defaults);
    CHECK(*wormedit::write_native_project(*parsed.value).value == *written.value);
}
