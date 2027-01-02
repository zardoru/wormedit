#include "formats/bms_program_import_internal.h"
#include "formats/native_project_migrations.h"
#include "native_project_test_fixture.h"

#include <wormedit/formats/bms.h>
#include <wormedit/formats/conversion.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace wormedit::native_project_test;

namespace {

auto legacy_schema3_bms_document() -> nlohmann::json {
    const std::string source = "#TITLE layers\n#PLAYER 1\n#BMP01 bg.png\n#BMP02 layer.png\n"
                              "#BMP03 layer2.png\n#00004:01\n#00007:02\n#0000A:03\n";
    const auto imported = wormedit::parse_bms_legacy_witness(
        std::as_bytes(std::span{source.data(), source.size()}));
    if (!imported.value.song) return {};
    const auto written = wormedit::write_native_project(*imported.value.song);
    if (!written.value) return {};
    auto legacy = nlohmann::json::parse(*written.value);
    auto& events = legacy["document"]["charts"][0]["bga_events"];
    for (auto& event : events) {
        if (event["kind"] == std::uint64_t{5}) event["kind"] = std::uint64_t{2};
    }
    legacy["document"]["schema_version"] = std::uint64_t{3};
    return legacy;
}

auto schema3_migrates_layer2_by_provenance(const nlohmann::json& legacy) -> bool {
    const auto migrated = decode_native_schema(legacy.dump());
    if (!migrated.value) return false;
    const auto& events = migrated.value->charts.front().bga_events;
    return events.size() == 3 && events[1].kind == wormedit::visual_event_kind_t::layer &&
           events[2].kind == wormedit::visual_event_kind_t::layer2;
}

auto schema3_without_provenance_keeps_legacy_layer(nlohmann::json legacy) -> bool {
    auto& event = legacy["document"]["charts"][0]["bga_events"][2];
    event["provenance"]["source_field"] = "legacy visual layer";
    const auto migrated = decode_native_schema(legacy.dump());
    return migrated.value && migrated.value->charts.front().bga_events[2].kind ==
                                wormedit::visual_event_kind_t::layer;
}

auto writing_schema3_keeps_layer2_provenance(nlohmann::json legacy) -> bool {
    const auto parsed = decode_native_schema(legacy.dump());
    if (!parsed.value) return false;
    auto song = *parsed.value;
    song.schema_version = 3;
    for (auto& event : song.charts.front().bga_events) {
        if (event.provenance.source_field.read().starts_with("0A slot "))
            event.kind = wormedit::visual_event_kind_t::layer;
    }
    const auto written = wormedit::write_native_project(song);
    if (!written.value) return false;
    const auto document = nlohmann::json::parse(*written.value);
    if (document["document"]["charts"][0]["bga_events"][2]["kind"] != std::uint64_t{5})
        return false;
    const auto roundtrip = decode_native_schema(*written.value);
    return roundtrip.value && roundtrip.value->charts.front().bga_events[2].kind ==
                                 wormedit::visual_event_kind_t::layer2;
}

struct migration_precision_result_t {
    bool migrated{};
    bool kind_preserved{};
    bool family_preserved{};
};

auto migration_does_not_narrow_enum_values(const nlohmann::json& legacy)
    -> migration_precision_result_t {
    auto document = legacy.at("document");
    auto& event = document["charts"][0]["bga_events"][2];
    const auto large_kind = (std::uint64_t{1} << 32U) + 2;
    const auto large_family = (std::uint64_t{1} << 32U) + 1;
    event["kind"] = large_kind;
    event["provenance"]["family"] = large_family;
    const auto outcome = wormedit::native_project_internal::migrate_document(
        document, 4, wormedit::native_project_internal::default_migrations());
    return {
        .migrated = outcome && *outcome ==
                    wormedit::native_project_internal::migration_phase_t::migrated,
        .kind_preserved = document["charts"][0]["bga_events"][2]["kind"] == large_kind,
        .family_preserved =
            document["charts"][0]["bga_events"][2]["provenance"]["family"] == large_family,
    };
}

namespace internal = wormedit::native_project_internal;

// Fake legacy shape: a valid current document stamped schema_version 1 with an extra
// `legacy_title` field that the injected step must fold away.
auto fake_legacy_fold(nlohmann::json& document) -> std::string {
    if (!document.contains("legacy_title")) {
        return "missing legacy_title";
    }
    document.erase("legacy_title");
    return {};
}

auto fake_v1_to_v2(nlohmann::json& document) -> std::string {
    document["chain"] = document.value("chain", std::string{}) + "1";
    return {};
}

auto fake_v0_to_v1_chain(nlohmann::json& document) -> std::string {
    document["chain"] = document.value("chain", std::string{}) + "0";
    return {};
}

auto failing_migration(nlohmann::json&) -> std::string {
    return "cannot upgrade";
}

auto legacy_project_bytes() -> std::string {
    const auto written = wormedit::write_native_project(rich_bmson_song());
    auto root = nlohmann::json::parse(*written.value);
    root["document"]["schema_version"] = 1;
    root["document"]["legacy_title"] = "old";
    return root.dump();
}

} // namespace

TEST_CASE("native project migrations: the current schema passes through the default table",
          "[unit][format][native-project][migration]") {
    CHECK(internal::default_migrations().front().from_version == 1);
    CHECK(internal::default_migrations().back().from_version == wormedit::current_document_schema_version - 1);
    const auto written = wormedit::write_native_project(rich_bmson_song());
    REQUIRE(written.value.has_value());
    auto document = nlohmann::json::parse(*written.value).at("document");
    REQUIRE(document.at("schema_version") == wormedit::current_document_schema_version);
    const auto before = document;
    const auto outcome = internal::migrate_document(document, wormedit::current_document_schema_version, internal::default_migrations());
    CHECK(outcome.value() == internal::migration_phase_t::unchanged);
    CHECK(document == before);
}

TEST_CASE("native schema 6 output groups migrate to Ask existing-files policy",
          "[unit][format][native-project][migration][output-group]") {
    const auto written = wormedit::write_native_project(rich_bmson_song());
    REQUIRE(written.value.has_value());
    auto root = nlohmann::json::parse(*written.value);
    const auto current = wormedit::parse_native_project(root.dump());
    require_bmson_condition(current.value.has_value());
    check_bmson_condition(current.value->output_groups.front().existing_files ==
                          wormedit::existing_files_policy_t::replace);
    root["document"]["schema_version"] = 6;
    root["document"]["output_groups"][0].erase("existing_files");

    const auto parsed = wormedit::parse_native_project(root.dump());
    INFO((parsed.diagnostics.empty() ? "no diagnostic" : parsed.diagnostics.front().message));
    REQUIRE(parsed.value.has_value());
    REQUIRE(parsed.value->schema_version == wormedit::current_document_schema_version);
    REQUIRE_FALSE(parsed.value->output_groups.empty());
    CHECK(parsed.value->output_groups.front().existing_files ==
          wormedit::existing_files_policy_t::ask);
}

namespace {

void check_migrated_stepmania_profiles(const wormedit::song_document_t& song) {
    REQUIRE(song.schema_version == wormedit::current_document_schema_version);
    REQUIRE(song.output_groups.size() == 4);
    CHECK(song.output_groups[0].stepmania->file_profile == wormedit::stepmania_profile_t::sm);
    CHECK(song.output_groups[1].stepmania->file_profile == wormedit::stepmania_profile_t::sm);
    CHECK(song.output_groups[2].stepmania->file_profile == wormedit::stepmania_profile_t::ssc);
}

void check_migrated_stepmania_defaults(const wormedit::song_document_t& song) {
    CHECK(song.output_groups[2].stepmania->timing_syntax ==
          wormedit::stepmania_timing_syntax_t::native_warps);
    CHECK(song.output_groups[2].stepmania->implementation_profile ==
          wormedit::stepmania_implementation_profile_t::unspecified);
    CHECK_FALSE(song.output_groups[3].stepmania);
}

void check_independent_stepmania_policies(const wormedit::song_document_t& expected,
                                          std::string_view bytes) {
    const auto parsed = wormedit::parse_native_project(bytes);
    REQUIRE(parsed.value);
    REQUIRE(parsed.value->output_groups.size() == 2);
    CHECK(parsed.value->output_groups[0].stepmania == expected.output_groups[0].stepmania);
    CHECK(parsed.value->output_groups[1].stepmania == expected.output_groups[1].stepmania);
}

void check_invalid_stepmania_policies_reject(std::string_view bytes) {
    auto root = nlohmann::json::parse(bytes);
    root["document"]["output_groups"][0]["stepmania"] = nullptr;
    CHECK_FALSE(wormedit::parse_native_project(root.dump()).value);
    root = nlohmann::json::parse(bytes);
    root["document"]["output_groups"][0]["stepmania"]["timing_syntax"] = 99;
    CHECK_FALSE(wormedit::parse_native_project(root.dump()).value);
}

} // namespace

TEST_CASE("native schema 7 derives explicit StepMania target policies",
          "[unit][format][native-project][migration][output-group][stepmania]") {
    const auto written = wormedit::write_native_project(rich_bmson_song());
    REQUIRE(written.value);
    auto root = nlohmann::json::parse(*written.value);
    auto& document = root["document"];
    document["schema_version"] = 7;
    const auto chart = document["charts"][0]["id"];
    document["output_groups"] = nlohmann::json::array({
        {{"name", "SM directory"},
         {"family", 2},
         {"charts", {chart}},
         {"relative_output_path", "sm"},
         {"existing_files", 0}},
        {{"name", "SM file"},
         {"family", 2},
         {"charts", {chart}},
         {"relative_output_path", "exports/chart.sm"},
         {"existing_files", 0}},
        {{"name", "SSC"},
         {"family", 2},
         {"charts", {chart}},
         {"relative_output_path", "exports/chart.ssc"},
         {"existing_files", 0}},
        {{"name", "BMSON"},
         {"family", 4},
         {"charts", {chart}},
         {"relative_output_path", "exports/chart.bmson"},
         {"existing_files", 0}},
    });

    const auto parsed = wormedit::parse_native_project(root.dump());
    INFO((parsed.diagnostics.empty() ? "no diagnostic" : parsed.diagnostics.front().message));
    REQUIRE(parsed.value);
    check_migrated_stepmania_profiles(*parsed.value);
    check_migrated_stepmania_defaults(*parsed.value);
}

TEST_CASE("native schema 8 preserves resolved typed output destinations",
          "[unit][format][native-project][migration][output-group]") {
    auto song = rich_bmson_song();
    const auto chart = song.charts.front().id;
    const auto stepmania = wormedit::stepmania_export_policy_t{};
    song.output_groups = {
        {.name = "Native",
         .family = wormedit::format_family_t::native_project,
         .charts = {chart},
         .destination_kind = wormedit::output_destination_kind_t::file,
         .relative_output_path = "exports/native/song.wormedit"},
        {.name = "StepMania",
         .family = wormedit::format_family_t::stepmania,
         .charts = {chart},
         .destination_kind = wormedit::output_destination_kind_t::file,
         .relative_output_path = "exports/stepmania/song.ssc",
         .stepmania = stepmania},
        {.name = "Dotted BMSON folder",
         .family = wormedit::format_family_t::bmson,
         .charts = {chart},
         .destination_kind = wormedit::output_destination_kind_t::directory,
         .relative_output_path = "exports/v1.2"},
    };
    const auto native = wormedit::convert_document(
        song, {.target = wormedit::format_family_t::native_project});
    require_bmson_condition(static_cast<bool>(native));
    auto stepmania_filename =
        std::filesystem::path{native.outputs.front().suggested_filename};
    stepmania_filename.replace_extension(".ssc");
    const auto written = wormedit::write_native_project(song);
    require_bmson_condition(written.value.has_value());
    auto root = nlohmann::json::parse(*written.value);
    root["document"]["schema_version"] = 8;
    root["document"]["output_groups"][0]["relative_output_path"] = "exports/native";
    root["document"]["output_groups"][1]["relative_output_path"] = "exports/stepmania";
    for (auto& group : root["document"]["output_groups"])
        group.erase("destination_kind");

    const auto parsed = wormedit::parse_native_project(root.dump());
    require_bmson_condition(parsed.value.has_value());
    require_bmson_condition(parsed.value->output_groups.size() == 3);
    check_bmson_condition(parsed.value->output_groups[0].relative_output_path ==
                          std::filesystem::path{"exports/native"} /
                              native.outputs.front().suggested_filename);
    check_bmson_condition(parsed.value->output_groups[1].relative_output_path ==
                          std::filesystem::path{"exports/stepmania"} / stepmania_filename);
    check_bmson_condition(parsed.value->output_groups[2].relative_output_path == "exports/v1.2");
    check_bmson_condition(parsed.value->output_groups[0].destination_kind ==
                          wormedit::output_destination_kind_t::file);
    check_bmson_condition(parsed.value->output_groups[2].destination_kind ==
                          wormedit::output_destination_kind_t::directory);
}

TEST_CASE("native StepMania target policies round trip independently and reject missing values",
          "[unit][format][native-project][output-group][stepmania]") {
    auto song = rich_bmson_song();
    const auto chart = song.charts.front().id;
    song.output_groups = {
        {.name = "SM",
         .family = wormedit::format_family_t::stepmania,
         .charts = {chart},
         .destination_kind = wormedit::output_destination_kind_t::file,
         .relative_output_path = "sm",
         .stepmania =
             wormedit::stepmania_export_policy_t{
                 .file_profile = wormedit::stepmania_profile_t::sm,
                 .timing_syntax = wormedit::stepmania_timing_syntax_t::legacy_negative_stop}},
        {.name = "SSC",
         .family = wormedit::format_family_t::stepmania,
         .charts = {chart},
         .destination_kind = wormedit::output_destination_kind_t::file,
         .relative_output_path = "ssc",
         .stepmania =
             wormedit::stepmania_export_policy_t{
                 .file_profile = wormedit::stepmania_profile_t::ssc,
                 .implementation_profile =
                     wormedit::stepmania_implementation_profile_t::stepmania_5_1}},
    };
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value);
    check_independent_stepmania_policies(song, *written.value);
    check_invalid_stepmania_policies_reject(*written.value);
}

TEST_CASE("native project migrations: schema 1 documents gain current default fields",
          "[unit][format][native-project][migration][sv-recipe]") {
    const auto written = wormedit::write_native_project(rich_bmson_song());
    REQUIRE(written.value.has_value());
    auto root = nlohmann::json::parse(*written.value);
    auto& recipe = root["document"]["charts"][0]["sv_recipes"][0];
    recipe.erase("expression_source");
    root["document"]["schema_version"] = 1;

    const auto parsed = wormedit::parse_native_project(root.dump());
    REQUIRE(parsed.value.has_value());
    CHECK(parsed.value->schema_version == wormedit::current_document_schema_version);
    CHECK(parsed.value->charts.front().sv_recipes.front().expression_source.empty());
    const auto rewritten = wormedit::write_native_project(*parsed.value);
    REQUIRE(rewritten.value.has_value());

    // A schema 1 file with malformed recipe structure still rejects.
    auto malformed = root;
    malformed["document"]["charts"][0]["sv_recipes"] = 5;
    CHECK_FALSE(wormedit::parse_native_project(malformed.dump()).value.has_value());
}

TEST_CASE("native project schema 1 migration supplies empty quantization presets",
          "[unit][format][native-project][migration][quantize-preset]") {
    const auto written = wormedit::write_native_project(rich_bmson_song());
    REQUIRE(written.value.has_value());
    auto root = nlohmann::json::parse(*written.value);
    root["document"].erase("quantization_presets");
    root["document"]["schema_version"] = 1;
    const auto parsed = wormedit::parse_native_project(root.dump());
    REQUIRE(parsed.value.has_value());
    CHECK(parsed.value->quantization_presets.empty());
}

TEST_CASE("native project schema 2 migration adds an empty preset list",
          "[unit][format][native-project][migration][quantize-preset]") {
    const auto written = wormedit::write_native_project(rich_bmson_song());
    REQUIRE(written.value.has_value());
    auto root = nlohmann::json::parse(*written.value);
    root["document"].erase("quantization_presets");
    root["document"]["schema_version"] = 2;

    const auto parsed = wormedit::parse_native_project(root.dump());
    REQUIRE(parsed.value.has_value());
    CHECK(parsed.value->schema_version == wormedit::current_document_schema_version);
    CHECK(parsed.value->quantization_presets.empty());
}

TEST_CASE("native project upgrades schema 2 in-memory documents without losing presets",
          "[unit][format][native-project][quantize-preset]") {
    auto song = rich_bmson_song();
    song.schema_version = 2;
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value.has_value());
    const auto root = nlohmann::json::parse(*written.value);
    CHECK(root["document"]["schema_version"] == wormedit::current_document_schema_version);
    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value.has_value());
    CHECK(parsed.value->quantization_presets == song.quantization_presets);
}

TEST_CASE("native schema 3 migration recovers Layer 2 only from BMS 0A provenance",
          "[unit][format][native-project][migration][bga]") {
    const auto legacy = legacy_schema3_bms_document();
    require_bmson_condition(!legacy.empty());
    check_bmson_condition(schema3_migrates_layer2_by_provenance(legacy));
    check_bmson_condition(schema3_without_provenance_keeps_legacy_layer(legacy));
    check_bmson_condition(writing_schema3_keeps_layer2_provenance(legacy));
    const auto precision = migration_does_not_narrow_enum_values(legacy);
    check_bmson_condition(precision.migrated);
    check_bmson_condition(precision.kind_preserved);
    check_bmson_condition(precision.family_preserved);
}

TEST_CASE("native project migrations: a legacy document migrates through the injected table",
          "[unit][format][native-project][migration]") {
    const std::array<internal::migration_t, 1> table{{{1, &fake_legacy_fold}}};
    const auto bytes = legacy_project_bytes();

    // The released table does not know the extra field, so the legacy document is rejected.
    const auto rejected = wormedit::parse_native_project(bytes);
    CHECK_FALSE(rejected.value.has_value());

    const auto migrated =
        internal::parse_native_project_with_migrations(bytes, {}, 2, table);
    REQUIRE(migrated.value.has_value());
    CHECK(migrated.value->schema_version == 2);
    const auto rewritten = wormedit::write_native_project(*migrated.value);
    REQUIRE(rewritten.value.has_value());
    CHECK(rewritten.value == wormedit::write_native_project(rich_bmson_song()).value);
}

TEST_CASE("native project migrations: steps run in order and stop at the target",
          "[unit][format][native-project][migration]") {
    const std::array<internal::migration_t, 2> table{
        {{1, &fake_v1_to_v2}, {0, &fake_v0_to_v1_chain}}};
    nlohmann::json document{{"schema_version", 0U}};
    const auto outcome = internal::migrate_document(document, 2, table);
    CHECK(outcome.value() == internal::migration_phase_t::migrated);
    CHECK(document.at("chain") == "01");
    CHECK(document.at("schema_version") == 2);

    nlohmann::json partial{{"schema_version", 0U}};
    CHECK(internal::migrate_document(partial, 1, table).value() ==
          internal::migration_phase_t::migrated);
    CHECK(partial.at("chain") == "0");
    CHECK(partial.at("schema_version") == 1);
}

TEST_CASE("native project migrations: future, malformed, and gapped versions reject",
          "[unit][format][native-project][migration][negative]") {
    const std::array<internal::migration_t, 1> table{{{1, &fake_v1_to_v2}}};
    nlohmann::json future{{"schema_version", 3U}};
    CHECK(internal::migrate_document(future, 2, table).error().code ==
          wormedit::failure_code_t::unsupported);
    CHECK(future.at("schema_version") == 3);

    nlohmann::json negative{{"schema_version", -1}};
    CHECK(internal::migrate_document(negative, 2, table).error().code ==
          wormedit::failure_code_t::invalid_request);
    nlohmann::json missing = nlohmann::json::object();
    CHECK(internal::migrate_document(missing, 2, table).error().code ==
          wormedit::failure_code_t::invalid_request);

    nlohmann::json gap{{"schema_version", 0U}};
    CHECK(internal::migrate_document(gap, 2, table).error().code ==
          wormedit::failure_code_t::not_found);
}

TEST_CASE("native project migrations: a failing step publishes no document",
          "[unit][format][native-project][migration][negative]") {
    const std::array<internal::migration_t, 1> table{{{1, &failing_migration}}};
    const auto result =
        internal::parse_native_project_with_migrations(legacy_project_bytes(), {}, 2, table);
    CHECK_FALSE(result.value.has_value());
    CHECK(has_code(result.diagnostics,
                   wormedit::native_project_diagnostic_code_t::invalid_document));

    nlohmann::json document{{"schema_version", 1U}, {"keep", true}};
    const auto before = document;
    CHECK(internal::migrate_document(document, 2, table).error().code ==
          wormedit::failure_code_t::invalid_data);
    CHECK(document == before);
}

TEST_CASE("Native schema nine migrates to inherited project settings", "[formats][native_project][project-settings]") {
    const auto written = wormedit::write_native_project(rich_bmson_song());
    REQUIRE(written.value);
    auto legacy = nlohmann::json::parse(*written.value);
    legacy["document"]["schema_version"] = 9;
    legacy["document"].erase("project_settings");
    const auto migrated = wormedit::parse_native_project(legacy.dump());
    REQUIRE(migrated.value);
    CHECK(migrated.value->schema_version == wormedit::current_document_schema_version);
    CHECK(migrated.value->settings == wormedit::project_settings_t{});
}

namespace {

void check_bookmark_schema_compatibility(const nlohmann::json& encoded, const wormedit::song_document_t& song) {
    const auto older_reader = internal::parse_native_project_with_migrations(
        encoded.dump(), {}, 23, internal::default_migrations());
    CHECK_FALSE(older_reader.value);
    CHECK(has_code(older_reader.diagnostics,
                   wormedit::native_project_diagnostic_code_t::unsupported_version));

    auto legacy = encoded;
    legacy["document"]["schema_version"] = 23U;
    const auto unbumped = wormedit::parse_native_project(legacy.dump());
    REQUIRE(unbumped.value);
    CHECK(unbumped.value->bookmark_orders == song.bookmark_orders);
}

auto make_schema_guard_song() -> wormedit::song_document_t {
    const auto source = read_binary(fixture_path("bms", "control-flow-fixed-values.bms"));
    const auto imported = wormedit::parse_bms_bytes(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    auto song = *imported.value.song;
    REQUIRE_FALSE(song.prepared_bms_programs.empty());
    // Exercise every optional top-level key as well as the always-written keys.
    song.chart_order = {song.read_charts().front()->id};
    song.sound_groups = {{.id = wormedit::sound_group_id_t{700}, .name = "Percussion"}};
    const auto sound = std::ranges::find_if(song.resources, [](const auto& resource) {
        return std::ranges::find(resource.roles, wormedit::resource_role_t::sample) != resource.roles.end();
    });
    REQUIRE(sound != song.resources.end());
    sound->sound_group = song.sound_groups.front().id;
    song.bookmark_orders = {{.chart = song.chart_order.front(), .bookmarks = {wormedit::object_id_t{999}}}};
    return song;
}

} // namespace

TEST_CASE("native schema 24 retains custom bookmark list order", "[native-project][bookmark-order]") {
    auto song = rich_bmson_song();
    song.bookmark_orders = {{.chart = song.charts.front().id,
        .bookmarks = {wormedit::object_id_t{999}, wormedit::object_id_t{998}}}};
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value);
    const auto encoded = nlohmann::json::parse(*written.value);
    CHECK(encoded.at("document").at("schema_version") == wormedit::current_document_schema_version);
    const auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value);
    CHECK(parsed.value->bookmark_orders == song.bookmark_orders);
    check_bookmark_schema_compatibility(encoded, song);
}

TEST_CASE("native schema 23 migrates without adding bookmark order or changing other bytes",
          "[native-project][bookmark-order][migration]") {
    const auto written = wormedit::write_native_project(rich_bmson_song());
    REQUIRE(written.value);
    auto legacy = nlohmann::json::parse(*written.value);
    legacy["document"]["schema_version"] = 23U;
    legacy["document"].erase("bookmark_orders");
    const auto old = wormedit::parse_native_project(legacy.dump());
    REQUIRE(old.value);
    CHECK(old.value->schema_version == wormedit::current_document_schema_version);
    CHECK(old.value->bookmark_orders.empty());
    const auto rewritten = wormedit::write_native_project(*old.value);
    REQUIRE(rewritten.value);
    legacy["document"]["schema_version"] = wormedit::current_document_schema_version;
    CHECK(*rewritten.value == legacy.dump() + '\n');
}

TEST_CASE("native schema 36 pins the persisted song document key set",
          "[unit][format][native-project][schema-guard]") {
    INFO("Persisted document keys changed: bump current_document_schema_version, add a migration, "
         "and update this schema/key-set guard together.");
    check_bmson_condition(wormedit::current_document_schema_version == 36);
    const auto song = make_schema_guard_song();
    const auto written = wormedit::write_native_project(song);
    INFO((written.diagnostics.empty() ? "no diagnostic" : written.diagnostics.front().message));
    require_bmson_condition(written.value);
    const auto document = nlohmann::json::parse(*written.value).at("document");
    std::vector<std::string> keys;
    for (const auto& [key, value] : document.items()) keys.push_back(key);
    const std::vector<std::string> schema25_keys{
        "audio_assets", "bookmark_orders", "chart_order", "charts", "export_cuts", "generator_recipes",
        "id", "metadata", "midi_assets", "output_groups", "prepared_bms_programs", "project_settings",
        "quantization_presets", "resources", "revision", "schema_version", "sound_groups", "storyboards",
        "sv_recipe_definitions", "visual_assets"};
    check_bmson_condition(keys == schema25_keys);
    keys.clear();
    const auto group_project = wormedit::write_native_project(rich_bmson_song());
    require_bmson_condition(group_project.value);
    const auto groups = nlohmann::json::parse(*group_project.value).at("document").at("output_groups");
    require_bmson_condition(!groups.empty());
    for (const auto& [key, value] : groups.front().items()) keys.push_back(key);
    check_bmson_condition(keys == std::vector<std::string>{"audio", "charts", "destination_kind", "existing_files", "family",
        "flatten_bms_branches", "name", "relative_output_path", "stepmania"});
}

TEST_CASE("native schema 25 saves output-group flattening and migrates schema 24 to preserve",
          "[native-project][migration][output-group][bms-flatten]") {
    auto song = rich_bmson_song();
    require_bmson_condition(!song.output_groups.empty());
    song.output_groups.front().flatten_bms_branches = true;
    const auto written = wormedit::write_native_project(song);
    require_bmson_condition(written.value);
    auto encoded = nlohmann::json::parse(*written.value);
    const auto parsed = wormedit::parse_native_project(*written.value);
    require_bmson_condition(parsed.value);
    check_bmson_condition(parsed.value->output_groups.front().flatten_bms_branches);
    const auto older = internal::parse_native_project_with_migrations(
        *written.value, {}, 24, internal::default_migrations());
    check_bmson_condition(!older.value);
    check_bmson_condition(has_code(older.diagnostics, wormedit::native_project_diagnostic_code_t::unsupported_version));
    encoded["document"]["schema_version"] = 24U;
    for (auto& group : encoded["document"]["output_groups"]) group.erase("flatten_bms_branches");
    const auto migrated = wormedit::parse_native_project(encoded.dump());
    INFO((migrated.diagnostics.empty() ? "no diagnostic" : migrated.diagnostics.front().message));
    require_bmson_condition(migrated.value);
    check_bmson_condition(migrated.value->schema_version == wormedit::current_document_schema_version);
    check_bmson_condition(!migrated.value->output_groups.front().flatten_bms_branches);
    const auto rewritten = wormedit::write_native_project(*migrated.value);
    require_bmson_condition(rewritten.value);
    encoded["document"]["schema_version"] = 25U;
    const auto absent_current = wormedit::parse_native_project(encoded.dump());
    require_bmson_condition(absent_current.value);
    check_bmson_condition(!absent_current.value->output_groups.front().flatten_bms_branches);
    for (auto& group : encoded["document"]["output_groups"]) group["flatten_bms_branches"] = false;
    encoded["document"]["schema_version"] = wormedit::current_document_schema_version;
    check_bmson_condition(nlohmann::json::parse(*rewritten.value) == encoded);
}
