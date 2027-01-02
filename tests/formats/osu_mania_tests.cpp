#include "osu_mania_test_fixture.h"

#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit::osu_mania_test;

TEST_CASE("osu!mania fixtures preserve source bytes, tags, bookmarks, kiai and samples",
          "[unit][format][osu-mania]") {
    const auto result = fixture("mania-tags-bookmarks-kiai.osu");
    REQUIRE(result.value.has_value());
    CHECK(result.ok());
    REQUIRE(result.value->metadata.format_groups.size() == 1);
    CHECK(result.value->metadata.format_groups.front().encoding.detected ==
          wormedit::text_encoding_t::utf8);
    CHECK(result.value->metadata.format_groups.front().encoding.unchanged_since_import);
    REQUIRE(result.value->metadata.format_groups.front().encoding.original_bytes);
    CHECK_FALSE(result.value->metadata.format_groups.front().encoding.original_bytes->empty());
    REQUIRE(result.value->charts.size() == 1);
    const auto& chart = result.value->charts.front();
    CHECK(chart.metadata.name == "4K fixture");
    CHECK(chart.metadata.author == "Wormedit");
    CHECK(result.value->metadata.ordered_search_tags ==
          std::vector<std::string>{"fixture", "semantic-roundtrip", "tags-with-hyphen"});
    REQUIRE(chart.bookmarks.size() == 3);
    CHECK(chart.bookmarks[0].audio_milliseconds == 1000);
    REQUIRE(chart.kiai.size() >= 2);
    CHECK(std::ranges::any_of(chart.kiai, [](const auto& event) {
        return event.enabled && event.retained_effect_bits == 9;
    }));
    CHECK(std::ranges::any_of(result.value->resources, [](const auto& resource) {
        return resource.name == "custom-hit.wav" &&
               std::ranges::find(resource.roles, wormedit::resource_role_t::sample) !=
                   resource.roles.end();
    }));
    REQUIRE(chart.measures.size() >= 3);
    CHECK(std::ranges::any_of(chart.measures, [](const auto& measure) {
        return std::ranges::any_of(measure.notes, [](const auto& note) {
            return note.kind == wormedit::note_kind_t::hold && note.end.has_value();
        });
    }));
    const auto diagnostics = wormedit::validate_document(*result.value);
    CHECK(diagnostics.empty());
}

namespace {

auto parse_comma_split_fixture() -> wormedit::osu_mania_parse_outcome_t {
    return parse_inline(
        "osu file format v14\n[General]\nMode:3\n[Difficulty]\nCircleSize:4\n[Events]\n"
        "0,0,\"bg,one.jpg\",0,0\nSample,500,0,\"tap.wav\",80\n[TimingPoints]\n"
        "0,500,4,0,0,100,1,0\n[HitObjects]\n64,192,1000,1,0,0:0:0:0:\"quoted\".wav\n");
}

auto has_resource(const wormedit::song_document_t& song, std::string_view name) -> bool {
    return std::ranges::find(song.resources, name, &wormedit::resource_entry_t::name) !=
           song.resources.end();
}

} // namespace

TEST_CASE("osu!mania splits lines on every comma and only trims quotes from event filenames",
          "[unit][format][osu-mania][events]") {
    const auto parsed = parse_comma_split_fixture();
    REQUIRE(parsed.value);
    CHECK(has_resource(*parsed.value, "bg"));
    CHECK(has_resource(*parsed.value, "tap.wav"));
    const auto* note = source_note(parsed.value->charts.front(), "64,");
    REQUIRE(note);
    REQUIRE(note->osu_hitsample);
    CHECK(note->osu_hitsample->filename == "\"quoted\".wav");
}

TEST_CASE("osu!mania writer rejects event filenames osu! would split at a comma",
          "[unit][format][osu-mania][events]") {
    auto song = parse_comma_split_fixture().value;
    REQUIRE(song);
    const auto background = std::ranges::find(song->resources, "bg", &wormedit::resource_entry_t::name);
    REQUIRE(background != song->resources.end());
    const auto asset = std::ranges::find(song->visual_assets, background->asset,
                                         &wormedit::visual_asset_t::id);
    REQUIRE(asset != song->visual_assets.end());
    asset->source_path = "bg,one.jpg";
    const auto rejected = write_inline(*song);
    CHECK_FALSE(rejected.value.has_value());
    CHECK(std::ranges::any_of(rejected.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_write_diagnostic_code_t::invalid_resource;
    }));
}

TEST_CASE("osu!mania version profiles preserve stable-v14 and lazer-v128 time semantics",
          "[unit][format][osu-mania][version]") {
    const auto stable = fixture("versioned-stable-v14.osu");
    REQUIRE(stable.value.has_value());
    REQUIRE_FALSE(!stable.ok());
    const auto& fields = stable.value->metadata.format_groups.front().ordered_fields;
    CHECK(std::ranges::find(fields, std::pair{std::string{"osu.file_format"}, std::string{"14"}}) !=
          fields.end());

    const auto written = write_inline(*stable.value);
    REQUIRE(written.value.has_value());
    CHECK(written.value->starts_with("osu file format v14\n"));

    const auto lazer = fixture("lazer-v128-fractional.osu");
    REQUIRE(lazer.value.has_value());
    REQUIRE_FALSE(!lazer.ok());
    const auto& lazer_fields = lazer.value->metadata.format_groups.front().ordered_fields;
    CHECK(std::ranges::find(lazer_fields, std::pair{std::string{"osu.file_format"},
                                                    std::string{"128"}}) != lazer_fields.end());
    constexpr std::array expected_lazer_fields{
        std::pair{"General.AudioLeadIn", "750"},
        std::pair{"General.PreviewTime", "12500"},
        std::pair{"General.SpecialStyle", "1"},
        std::pair{"General.WidescreenStoryboard", "1"},
        std::pair{"General.SamplesMatchPlaybackRate", "1"},
        std::pair{"Editor.DistanceSpacing", "1.25"},
        std::pair{"Editor.BeatDivisor", "6"},
        std::pair{"Editor.GridSize", "8"},
        std::pair{"Editor.TimelineZoom", "2.5"},
        std::pair{"Editor.VelocityPresets", "0.5,1,2"},
        std::pair{"Metadata.TitleUnicode", "Lazer v128 metadata fixture"},
        std::pair{"Metadata.Source", "Official encoder inventory audit"},
        std::pair{"Metadata.BeatmapID", "123"},
        std::pair{"Metadata.BeatmapSetID", "456"},
        std::pair{"Difficulty.HPDrainRate", "5"},
        std::pair{"Difficulty.OverallDifficulty", "8"},
        std::pair{"Difficulty.ApproachRate", "9"},
        std::pair{"Difficulty.SliderMultiplier", "1.4"},
        std::pair{"Difficulty.SliderTickRate", "1"},
    };
    std::size_t previous_field_index{};
    for (const auto& expected : expected_lazer_fields) {
        const auto found = std::ranges::find(lazer_fields, std::pair<std::string, std::string>{expected});
        CAPTURE(expected.first, expected.second);
        REQUIRE(found != lazer_fields.end());
        const auto field_index = static_cast<std::size_t>(found - lazer_fields.begin());
        CHECK(field_index >= previous_field_index);
        previous_field_index = field_index;
    }
    REQUIRE(lazer.value->charts.front().measures.size() >= 1);
    std::size_t lazer_note_count{};
    bool found_hold{};
    for (const auto& measure : lazer.value->charts.front().measures) {
        lazer_note_count += measure.notes.size();
        found_hold = found_hold || std::ranges::any_of(measure.notes, [](const auto& note) {
                         return note.kind == wormedit::note_kind_t::hold && note.end.has_value();
                     });
    }
    CHECK(lazer_note_count == 2);
    CHECK(found_hold);

    const auto lazer_written = write_inline(*lazer.value);
    REQUIRE(lazer_written.value.has_value());
    CHECK(lazer_written.value->starts_with("osu file format v128\n"));
    CHECK(lazer_written.value->find(",192,1000.5,1,") != std::string::npos);
    CHECK(lazer_written.value->find(",192,1200.5,128,0,1400.5:") != std::string::npos);
    CHECK(lazer_written.value->find("VelocityPresets:0.5,1,2") != std::string::npos);
    CHECK(lazer_written.value->find("SamplesMatchPlaybackRate:1") != std::string::npos);
    CHECK_FALSE(std::ranges::any_of(lazer_written.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code ==
               wormedit::osu_mania_write_diagnostic_code_t::timestamp_quantization;
    }));
    const auto lazer_reparsed = parse_inline(*lazer_written.value);
    REQUIRE(lazer_reparsed.value.has_value());
    REQUIRE_FALSE(!lazer_reparsed.ok());
    const auto& reparsed_fields = lazer_reparsed.value->metadata.format_groups.front().ordered_fields;
    for (const auto& expected : expected_lazer_fields) {
        CAPTURE(expected.first, expected.second);
        CHECK(std::ranges::find(reparsed_fields, std::pair<std::string, std::string>{expected}) != reparsed_fields.end());
    }

    auto edited_lazer = *lazer.value;
    auto& edited_note = edited_lazer.charts.front().measures.front().notes.front();
    ++edited_note.position.row;
    const auto edited_lazer_written = write_inline(edited_lazer);
    REQUIRE(edited_lazer_written.value.has_value());
    CHECK(edited_lazer_written.value->starts_with("osu file format v128\n"));
    CHECK(edited_lazer_written.value->find(",192,1002.5,1,") != std::string::npos);
    const auto edited_lazer_reparsed = parse_inline(*edited_lazer_written.value);
    REQUIRE(edited_lazer_reparsed.value.has_value());
    REQUIRE_FALSE(!edited_lazer_reparsed.ok());

    const auto stable_conversion =
        write_inline(*lazer.value, {.profile = wormedit::osu_mania_file_profile_t::stable_v14});
    REQUIRE(stable_conversion.value.has_value());
    CHECK(stable_conversion.value->starts_with("osu file format v14\n"));
    CHECK(stable_conversion.value->find(",192,1001,1,") != std::string::npos);
    CHECK(stable_conversion.value->find(",192,1201,128,0,1401:") != std::string::npos);
    CHECK(std::ranges::any_of(stable_conversion.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code ==
               wormedit::osu_mania_write_diagnostic_code_t::timestamp_quantization;
    }));

    const auto future = parse_inline("osu file format v129\n");
    CHECK_FALSE(future.value.has_value());
    CHECK(has_code(future, wormedit::osu_mania_parse_diagnostic_code_t::unsupported_version));

    constexpr std::string_view fractional_v14 =
        "osu file format v14\n[General]\nMode:3\n[Difficulty]\nCircleSize:4\n"
        "[TimingPoints]\n0,500,4,0,0,100,1,0\n"
        "[HitObjects]\n64,192,1000.5,1,0,0:0:0:0:\n";
    const auto stable_fraction = parse_inline(fractional_v14);
    CHECK_FALSE(stable_fraction.value.has_value());
    CHECK(
        has_code(stable_fraction, wormedit::osu_mania_parse_diagnostic_code_t::invalid_hit_object));

    constexpr std::string_view nonfinite_v128 =
        "osu file format v128\n[General]\nMode:3\n[Difficulty]\nCircleSize:4\n"
        "[TimingPoints]\n0,500,4,0,0,100,1,0\n"
        "[HitObjects]\n64,192,nan,1,0,0:0:0:0:\n";
    const auto lazer_nonfinite = parse_inline(nonfinite_v128);
    CHECK_FALSE(lazer_nonfinite.value.has_value());
    CHECK(
        has_code(lazer_nonfinite, wormedit::osu_mania_parse_diagnostic_code_t::invalid_hit_object));

    const auto legacy = parse_inline("osu file format v4\n");
    CHECK_FALSE(legacy.value.has_value());
    CHECK(has_code(legacy, wormedit::osu_mania_parse_diagnostic_code_t::unsupported_version));

    const auto malformed = parse_inline("osu file format vfuture\n");
    CHECK_FALSE(malformed.value.has_value());
    CHECK(has_code(malformed, wormedit::osu_mania_parse_diagnostic_code_t::malformed_field));

    const auto missing = parse_inline("[General]\nMode:3\n");
    CHECK_FALSE(missing.value.has_value());
    CHECK(has_code(missing, wormedit::osu_mania_parse_diagnostic_code_t::malformed_field));
}

TEST_CASE("osu!mania reader rejects non-mania and malformed sources atomically",
          "[unit][format][osu-mania][negative]") {
    const auto non_mania = fixture("negative-non-mania.osu");
    CHECK_FALSE(non_mania.value.has_value());
    CHECK(has_code(non_mania, wormedit::osu_mania_parse_diagnostic_code_t::unsupported_mode));

    constexpr std::string_view malformed = R"osu(osu file format v14
[General]
Mode:3
[Difficulty]
CircleSize:4
[TimingPoints]
0,0,4,2,1,70,1,0
[HitObjects]
64,192,1000,1,0
)osu";
    const auto invalid = wormedit::parse_osu_mania_bytes(bytes(malformed));
    CHECK_FALSE(invalid.value.has_value());
    CHECK(!invalid.ok());
}

TEST_CASE("osu!mania reader enforces caller-provided source and event bounds",
          "[unit][format][osu-mania][limits]") {
    const auto source = bytes(rewiring_source);
    const auto byte_limited =
        wormedit::parse_osu_mania_bytes(source, {.max_source_bytes = source.size() - 1});
    CHECK_FALSE(byte_limited.value.has_value());
    CHECK(has_code(byte_limited, wormedit::osu_mania_parse_diagnostic_code_t::source_limit));

    const auto event_limited = wormedit::parse_osu_mania_bytes(source, {.max_events = 1});
    CHECK_FALSE(event_limited.value.has_value());
    CHECK(has_code(event_limited, wormedit::osu_mania_parse_diagnostic_code_t::event_limit));

    // The source has thirteen timing, hit-object and event rows. Its two expanded
    // bookmarks must be included in the same caller-provided event budget.
    const auto bookmark_limited = wormedit::parse_osu_mania_bytes(source, {.max_events = 13});
    CHECK_FALSE(bookmark_limited.value.has_value());
    CHECK(has_code(bookmark_limited, wormedit::osu_mania_parse_diagnostic_code_t::event_limit));
}

TEST_CASE("osu shared parse warnings remain independent of song presence", "[unit][osu-mania][results]") {
    using namespace wormedit;
    osu_mania_parse_outcome_t parsed{.diagnostics = {{.severity = diagnostic_severity_t::warning, .message = "warning"}}};
    CHECK(parsed.ok());
    const auto legacy = std::move(parsed);
    CHECK(legacy.ok());
    CHECK_FALSE(legacy.value);
    CHECK(legacy.diagnostics.front().message == "warning");
}
