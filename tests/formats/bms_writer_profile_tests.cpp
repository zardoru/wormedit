#include "bms_writer_test_fixture.h"
#include "formats/bms_writer_internal.h"

#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>
#include <wormedit/formats/conversion.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>

using namespace wormedit::bms_writer_test;

namespace {

auto standard_5k_fixture_import() -> wormedit::bms_parse_outcome_t {
    return parse(read_fixture_text("bms/profiles/bms-5k-standard.bms"),
                 {.lane_profile_id = "bms-5k-outside-scratch"});
}

auto write_standard_5k_fixture() -> std::optional<std::string> {
    const auto imported = standard_5k_fixture_import();
    if (!imported.value.song) return std::nullopt;
    const auto written = wormedit::write_bms_legacy_witness(
        *imported.value.song, {.lane_profile_id = "bms-5k-outside-scratch",
                         .preserve_unchanged_source = false});
    return written.value;
}

auto has_standard_5k_channels(std::string_view text) -> bool {
    constexpr std::array channels{"11", "12", "13", "14", "15", "16"};
    return std::ranges::all_of(channels, [text](const auto channel) {
        return text.find(std::string("#000") + channel + ":01") != std::string_view::npos;
    }) && text.find("#00017:") == std::string_view::npos;
}

} // namespace

TEST_CASE("standard BMS 5K fixture imports five keys and scratch", "[unit][format][bms][5k-standard]") {
    const auto imported = standard_5k_fixture_import();
    REQUIRE(imported.value.song);
    REQUIRE(imported.ok());
    REQUIRE(imported.value.song->charts.front().lane_layouts.front().layout.lanes.size() == 6);
    REQUIRE(imported.value.song->charts.front().measures.front().notes.size() == 6);
}

TEST_CASE("standard BMS 5K writer emits all six mapped channels and no auxiliary channel",
          "[unit][format][bms][writer][5k-standard]") {
    const auto written = write_standard_5k_fixture();
    REQUIRE(written);
    CHECK(has_standard_5k_channels(*written));
}

TEST_CASE("standard BMS 5K writer output round-trips the six lanes", "[unit][format][bms][5k-standard]") {
    const auto written = write_standard_5k_fixture();
    REQUIRE(written);
    const auto reparsed = parse(*written, {.lane_profile_id = "bms-5k-outside-scratch"});
    REQUIRE(reparsed.value.song);
    CHECK(reparsed.ok());
    CHECK(reparsed.value.song->charts.front().lane_layouts.front().layout.lanes.size() == 6);
    CHECK(reparsed.value.song->charts.front().measures.front().notes.size() == 6);
}

TEST_CASE("BMS player profiles accept paired extension fixtures and reject LR2 losses", "[bms][writer][player-profile]") {
    const std::string extension = GENERATE("lnmode", "scroll", "preview", "timing");
    for (const std::string profile : {"beatoraja", "lr2"}) {
        const auto source = read_fixture_text("bms/export-" + profile + "-" + extension + ".bms");
        const auto imported = parse(source);
        require_bms_export(imported.value.song);
        const auto modern = wormedit::write_bms_legacy_witness(*imported.value.song);
        require_bms_export(modern.value);
        require_bms_export(*modern.value == source);
        auto options = *wormedit::bms_write_options_t::from_profile("lr2_compatible");
        const auto classic = wormedit::write_bms_legacy_witness(*imported.value.song, options);
        const bool compatible = profile == "lr2" || extension == "timing";
        require_bms_export(classic.value.has_value() == compatible);
        if (compatible) {
            require_bms_export(classic.value);
            require_bms_export(*classic.value == source);
        } else require_bms_export(has_error(classic, wormedit::bms_write_diagnostic_code_t::lossy_transform));
    }
}

TEST_CASE("BMS profiles preserve selected source bytes and transcode legacy Japanese by default", "[bms][writer][player-profile][encoding]") {
    const auto legacy = read_fixture_text("bms/export-lr2-encoding.bms");
    const auto utf8 = read_fixture_text("bms/export-beatoraja-encoding.bms");
    const auto imported = parse(legacy, {.encoding_override = wormedit::text_encoding_t::cp932});
    require_bms_export(imported.value.song);
    const auto modern = wormedit::write_bms_legacy_witness(*imported.value.song);
    require_bms_export(modern.value);
    require_bms_export(*modern.value == utf8);
    wormedit::bms_write_options_t preserve{.convert_untouched_source_to_utf8 = false};
    require_bms_export(wormedit::write_bms_legacy_witness(*imported.value.song, preserve).value == legacy);
    auto classic = *wormedit::bms_write_options_t::from_profile("lr2_compatible");
    require_bms_export(wormedit::write_bms_legacy_witness(*imported.value.song, classic).value == legacy);
    const auto unicode = parse(utf8);
    require_bms_export(unicode.value.song);
    require_bms_export(wormedit::write_bms_legacy_witness(*unicode.value.song, classic).value == legacy);
    auto song = *unicode.value.song;
    song.metadata.title = "Cannot encode 😀";
    classic.preserve_unchanged_source = false;
    classic.lane_profile_id = "bme-7k-outside-scratch";
    const auto rejected = wormedit::write_bms_legacy_witness(song, classic);
    for (const auto& diagnostic : rejected.diagnostics) UNSCOPED_INFO(diagnostic.message);
    require_bms_export(has_error(rejected, wormedit::bms_write_diagnostic_code_t::unrepresentable_text));
}

TEST_CASE("BMS authored scrolls export and reimport exact SC channel multipliers", "[bms][writer][player-profile][scroll]") {
    auto imported = parse(read_fixture_text("bms/export-beatoraja-scroll.bms"),
                          {.lane_profile_id = "bme-7k-outside-scratch"});
    require_bms_export(imported.value.song);
    auto& song = *imported.value.song;
    auto& chart = song.charts.front();
    require_bms_export(chart.measures.front().notes.size() == 1);
    require_bms_export(chart.scrolls.size() == 1);
    require_bms_export(chart.scrolls.front().multiplier == wormedit::signed_rational_t{1, 2});
    chart.scrolls.front().multiplier = {-3, 4};
    chart.scrolls.push_back({.id = wormedit::object_id_t{9999},
        .position = {chart.measures.front().id, 0}, .multiplier = {0, 1}});
    const auto written = wormedit::write_bms_legacy_witness(song, {.lane_profile_id = "bme-7k-outside-scratch", .preserve_unchanged_source = false});
    for (const auto& diagnostic : written.diagnostics) UNSCOPED_INFO(diagnostic.message);
    require_bms_export(written.value);
    require_bms_export(written.value->find("#SCROLL01 -0.75") != std::string::npos);
    const auto reparsed = parse(*written.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    require_bms_export(reparsed.value.song);
    require_bms_export(reparsed.value.song->charts.front().measures.front().notes.size() == 1);
    const auto& scrolls = reparsed.value.song->charts.front().scrolls;
    require_bms_export(scrolls.size() == 2);
    require_bms_export(scrolls[0].multiplier == wormedit::signed_rational_t{0, 1});
    require_bms_export(scrolls[1].multiplier == wormedit::signed_rational_t{-3, 4});
    require_bms_export(has_error(wormedit::write_bms_legacy_witness(song, {.profile = wormedit::bms_export_profile_t::lr2_compatible}),
                    wormedit::bms_write_diagnostic_code_t::lossy_transform));
}

TEST_CASE("BMS conversion chooses player profiles without treating them as lane profiles", "[bms][writer][player-profile][conversion]") {
    const std::string profile = GENERATE("beatoraja", "lr2_compatible");
    const auto imported = parse(read_fixture_text("bms/export-lr2-timing.bms"),
        {.lane_profile_id = "bme-7k-outside-scratch"});
    require_bms_export(imported.value.song);
    wormedit::conversion_request_t request{.target = wormedit::format_family_t::bms,
        .target_profile = profile};
    const auto converted = wormedit::convert_document(*imported.value.song, request);
    require_bms_export(converted);
    require_bms_export(converted.outputs.size() == 1);
    require_bms_export(converted.outputs.front().reimport_validated);
    auto modern = parse(read_fixture_text("bms/export-beatoraja-preview.bms"),
        {.lane_profile_id = "bme-7k-outside-scratch"});
    require_bms_export(modern.value.song);
    const auto preview = wormedit::convert_document(*modern.value.song, request);
    require_bms_export(static_cast<bool>(preview) == (profile == "beatoraja"));
    if (profile == "lr2_compatible") require_bms_export(preview.outputs.empty());
}

TEST_CASE("BMS player policy can be combined with an explicit lane map", "[bms][writer][player-profile][conversion]") {
    const auto profile = GENERATE(wormedit::bms_export_profile_t::beatoraja,
                                  wormedit::bms_export_profile_t::lr2_compatible);
    const auto imported = parse(read_fixture_text("bms/export-beatoraja-encoding.bms"),
                                {.lane_profile_id = "bme-7k-outside-scratch"});
    require_bms_export(imported.value.song);
    const wormedit::conversion_request_t request{.target = wormedit::format_family_t::bms,
        .target_profile = "bme-7k-outside-scratch", .encoding = profile == wormedit::bms_export_profile_t::beatoraja
            ? wormedit::text_encoding_t::utf8 : wormedit::text_encoding_t::cp932,
        .loss_policy = wormedit::loss_policy_t::warn, .bms_profile = profile};
    const auto converted = wormedit::convert_document(*imported.value.song, request);
    require_bms_export(converted);
    require_bms_export(converted.outputs.size() == 1);
    require_bms_export(converted.outputs.front().reimport_validated);
    require_bms_export(converted.outputs.front().suggested_filename.ends_with(".bme"));
    const auto reparsed = parse(converted.outputs.front().bytes,
        {.encoding_override = request.encoding, .lane_profile_id = "bme-7k-outside-scratch"});
    require_bms_export(reparsed.value.song);
    require_bms_export(reparsed.value.song->charts.front().measures.front().notes.size() == 1);
}
