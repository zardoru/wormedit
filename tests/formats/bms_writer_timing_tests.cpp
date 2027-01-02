#include "bms_writer_test_fixture.h"
#include "formats/bms_writer_internal.h"

#include <wormedit/core/timing.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::bms_writer_test;

namespace {

auto plain_timing_song() -> wormedit::song_document_t {
    constexpr std::string_view source =
        "#PLAYER 1\n; keep this timing comment\n#TITLE Ordinary timing\n"
        "#X-WORMEDIT-UNKNOWN keep this header\n#BPM 120\n#BPM01 150\n#STOP01 48\n"
        "#WAV01 kick.wav\n#00011:0100\n#00008:0001\n#00009:0001\n";
    auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    REQUIRE(imported.value.song->charts.front().bpms.size() == 2);
    REQUIRE(imported.value.song->charts.front().pauses.size() == 1);
    return std::move(*imported.value.song);
}

void check_plain_timing_values(const wormedit::chart_document_t& chart) {
    REQUIRE(chart.bpms.size() == 2);
    REQUIRE(chart.pauses.size() == 1);
    CHECK(chart.bpms.back().beats_per_minute == wormedit::signed_rational_t{180, 1});
    CHECK(chart.bpms.back().position.row == chart.divisions_per_standard_measure / 4);
    CHECK(chart.pauses.front().position.row == chart.divisions_per_standard_measure / 2);
    CHECK(chart.pauses.front().duration == wormedit::signed_rational_t{96, 1});
}

void check_fixed_selector_flatten(const wormedit::song_document_t& song, std::string_view selector) {
    const auto flattened = wormedit::write_bms_legacy_witness(song,
        {.branch_policy = wormedit::bms_branch_policy_t::flatten_active});
    REQUIRE(flattened.value);
    CHECK(flattened.value->find(selector) == std::string::npos);
    CHECK(has_warning(flattened, wormedit::bms_write_diagnostic_code_t::lossy_transform));
}

} // namespace

TEST_CASE("Default BMS export emits edited plain timing without discarding root statements",
          "[unit][format][bms][writer][timing-policy]") {
    auto song = plain_timing_song();
    auto& chart = song.charts.front();
    chart.bpms.back().position.row = chart.divisions_per_standard_measure / 4;
    chart.bpms.back().beats_per_minute = {180, 1};
    chart.pauses.front().position.row = chart.divisions_per_standard_measure / 2;
    chart.pauses.front().duration = {96, 1};
    // Direct model edits in writer tests must bypass the unchanged-source shortcut;
    // the branch policy itself remains the default preserve-tree policy.
    const auto written = wormedit::write_bms_legacy_witness(song, {.preserve_unchanged_source = false});
    REQUIRE(written.value);
    CHECK(written.value->find("; keep this timing comment") != std::string::npos);
    CHECK(written.value->find("#X-WORMEDIT-UNKNOWN keep this header") != std::string::npos);
    const auto reparsed = parse(*written.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reparsed.value.song);
    check_plain_timing_values(reparsed.value.song->charts.front());
}

TEST_CASE("Default BMS timing export still rejects unsupported pause units",
          "[unit][format][bms][writer][timing-policy]") {
    auto song = plain_timing_song();
    song.charts.front().pauses.front().source_unit = GENERATE(wormedit::pause_unit_t::seconds,
        wormedit::pause_unit_t::milliseconds, wormedit::pause_unit_t::beats);
    const auto written = wormedit::write_bms_legacy_witness(song, {.preserve_unchanged_source = false});
    CHECK_FALSE(written.value);
    CHECK(has_error(written, wormedit::bms_write_diagnostic_code_t::unsupported_feature));
}

TEST_CASE("Default BMS timing export rejects ambiguous BPM ordering rather than dropping events",
          "[unit][format][bms][writer][timing-policy]") {
    auto song = plain_timing_song();
    auto& chart = song.charts.front();
    chart.bpms.back().position = chart.bpms.front().position;
    const auto written = wormedit::write_bms_legacy_witness(song, {.preserve_unchanged_source = false});
    CHECK_FALSE(written.value);
    CHECK(has_error(written, wormedit::bms_write_diagnostic_code_t::duplicate_event));
}

TEST_CASE("Preserve-tree keeps fixed BMS selectors even without conditional branches",
          "[unit][format][bms][writer][timing-policy]") {
    const auto selector = GENERATE(std::string("#SETRANDOM 1"), std::string("#SETSWITCH 1"));
    auto imported = parse(selector + "\n#PLAYER 1\n#TITLE Fixed selector\n#BPM 120\n"
        "#WAV01 kick.wav\n#00011:01\n", {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    auto& song = *imported.value.song;
    song.metadata.title = "Edited fixed selector";
    const auto written = wormedit::write_bms_legacy_witness(song, {.preserve_unchanged_source = false});
    REQUIRE(written.value);
    CHECK(occurrences(*written.value, selector) == 1);
    const auto reparsed = parse(*written.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reparsed.value.song);
    CHECK(reparsed.value.song->charts.front().bms_control_tree->has_control_flow());
    check_fixed_selector_flatten(song, selector);
}

TEST_CASE("BMS writer preserves mixed root and branch timing statements",
          "[unit][format][bms][writer]") {
    constexpr std::string_view source =
        "#PLAYER 1\n#TITLE Mixed timing\n#BPM 120\n#BPM01 150\n#STOP01 48\n"
        "#00008:0001\n#00009:0001\n#RANDOM 2\n#IF 1\n#BPM 180\n#BPM02 200\n"
        "#STOP02 96\n#00008:0002\n#00009:0002\n#ELSE\n#BPM 240\n#BPM03 220\n"
        "#STOP03 144\n#00008:0003\n#00009:0003\n#ENDIF\n#ENDRANDOM\n";
    wormedit::bms_parse_options_t parse_options;
    parse_options.lane_profile_id = "bme-7k-outside-scratch";
    parse_options.branch_choices.push_back(
        {.control_source_order = line_order(source, "#RANDOM 2"), .selected_value = 1});
    const auto imported = parse(source, parse_options);
    REQUIRE(imported.value.song.has_value());

    auto edited = *imported.value.song;
    edited.metadata.title = "Edited mixed timing";
    wormedit::bms_write_options_t options;
    options.lane_profile_id = "bme-7k-outside-scratch";
    options.preserve_unchanged_source = false;
    const auto written = wormedit::write_bms_legacy_witness(edited, options);
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
    CHECK(occurrences(*written.value, "#BPM 120") == 1);
    CHECK(occurrences(*written.value, "#BPM 180") == 1);
    CHECK(occurrences(*written.value, "#BPM 240") == 1);
    CHECK(occurrences(*written.value, "#BPM01 150") == 1);
    CHECK(occurrences(*written.value, "#BPM02 200") == 1);
    CHECK(occurrences(*written.value, "#BPM03 220") == 1);
    CHECK(occurrences(*written.value, "#STOP01 48") == 1);
    CHECK(occurrences(*written.value, "#STOP02 96") == 1);
    CHECK(occurrences(*written.value, "#STOP03 144") == 1);
    CHECK(occurrences(*written.value, "#00008:0001") == 1);
    CHECK(occurrences(*written.value, "#00008:0002") == 1);
    CHECK(occurrences(*written.value, "#00008:0003") == 1);
    CHECK(occurrences(*written.value, "#00009:0001") == 1);
    CHECK(occurrences(*written.value, "#00009:0002") == 1);
    CHECK(occurrences(*written.value, "#00009:0003") == 1);

    const auto random_order = line_order(*written.value, "#RANDOM 2");
    parse_options.branch_choices = {{.control_source_order = random_order, .selected_value = 1}};
    const auto first = parse(*written.value, parse_options);
    REQUIRE(first.value.song.has_value());
    CHECK(std::ranges::any_of(first.value.song->charts.front().bpms, [](const auto& bpm) {
        return bpm.beats_per_minute == wormedit::signed_rational_t{180, 1};
    }));
    CHECK(std::ranges::any_of(first.value.song->charts.front().pauses, [](const auto& pause) {
        return pause.duration == wormedit::signed_rational_t{96, 1};
    }));

    parse_options.branch_choices.front().selected_value = 2;
    const auto second = parse(*written.value, parse_options);
    REQUIRE(second.value.song.has_value());
    CHECK(std::ranges::any_of(second.value.song->charts.front().bpms, [](const auto& bpm) {
        return bpm.beats_per_minute == wormedit::signed_rational_t{240, 1};
    }));
    CHECK(std::ranges::any_of(second.value.song->charts.front().pauses, [](const auto& pause) {
        return pause.duration == wormedit::signed_rational_t{144, 1};
    }));

    auto edited_timing = *imported.value.song;
    const auto branch_bpm_order = line_order(source, "#BPM 180");
    const auto branch_bpm =
        std::ranges::find_if(edited_timing.charts.front().bpms, [&](const auto& bpm) {
            return bpm.provenance.source_order == branch_bpm_order;
        });
    REQUIRE(branch_bpm != edited_timing.charts.front().bpms.end());
    branch_bpm->beats_per_minute = {181, 1};
    const auto edited_bpm = wormedit::write_bms_legacy_witness(edited_timing, options);
    REQUIRE(edited_bpm.value.has_value());
    CHECK(edited_bpm.ok());
    CHECK(occurrences(*edited_bpm.value, "#BPM 181") == 1);
    CHECK(occurrences(*edited_bpm.value, "#BPM 240") == 1);
    const auto edited_random_order = line_order(*edited_bpm.value, "#RANDOM 2");
    parse_options.branch_choices = {
        {.control_source_order = edited_random_order, .selected_value = 1}};
    const auto edited_branch_bpm = parse(*edited_bpm.value, parse_options);
    REQUIRE(edited_branch_bpm.value.song.has_value());
    CHECK(std::ranges::any_of(edited_branch_bpm.value.song->charts.front().bpms, [](const auto& bpm) {
        return bpm.beats_per_minute == wormedit::signed_rational_t{181, 1};
    }));
    parse_options.branch_choices.front().selected_value = 2;
    const auto untouched_sibling_bpm = parse(*edited_bpm.value, parse_options);
    REQUIRE(untouched_sibling_bpm.value.song.has_value());
    CHECK(std::ranges::any_of(untouched_sibling_bpm.value.song->charts.front().bpms, [](const auto& bpm) {
        return bpm.beats_per_minute == wormedit::signed_rational_t{240, 1};
    }));

    auto edited_root_channel_bpm = *imported.value.song;
    REQUIRE_FALSE(edited_root_channel_bpm.charts.front().bpms.empty());
    edited_root_channel_bpm.charts.front().bpms.front().beats_per_minute = {121, 1};
    const auto rejected_root_channel_bpm = wormedit::write_bms_legacy_witness(edited_root_channel_bpm, options);
    CHECK_FALSE(rejected_root_channel_bpm.value.has_value());
    CHECK(has_error(rejected_root_channel_bpm,
                    wormedit::bms_write_diagnostic_code_t::branch_provenance));

    auto edited_pause = *imported.value.song;
    REQUIRE_FALSE(edited_pause.charts.front().pauses.empty());
    edited_pause.charts.front().pauses.front().duration = {49, 1};
    const auto rejected_pause = wormedit::write_bms_legacy_witness(edited_pause, options);
    CHECK_FALSE(rejected_pause.value.has_value());
    CHECK(has_error(rejected_pause, wormedit::bms_write_diagnostic_code_t::branch_provenance));
}

TEST_CASE("BMS active flatten serializes projected BPM, STOP, and fractional measures",
          "[unit][format][bms][writer]") {
    constexpr std::string_view source =
        "#PLAYER 1\n#TITLE Flatten timing\n#BPM 120\n#BPM01 180\n#BPM02 240\n"
        "#STOP01 48\n#STOP02 96\n#RANDOM 2\n#IF 1\n#00002:0.75\n"
        "#00008:00010002\n#00009:00010002\n#ELSE\n#00002:1.25\n"
        "#00008:0003\n#00009:0002\n#ENDIF\n#ENDRANDOM\n";
    wormedit::bms_parse_options_t parse_options;
    parse_options.lane_profile_id = "bme-7k-outside-scratch";
    parse_options.branch_choices = {
        {.control_source_order = line_order(source, "#RANDOM 2"), .selected_value = 1}};
    const auto imported = parse(source, parse_options);
    REQUIRE(imported.value.song.has_value());
    REQUIRE(imported.ok());
    const auto& projected = imported.value.song->charts.front();
    REQUIRE(projected.bpms.size() == 3);
    REQUIRE(projected.pauses.size() == 2);
    CHECK((projected.measures.front().definition.length == wormedit::rational_t{3, 4}));

    wormedit::bms_write_options_t preserve_options;
    preserve_options.lane_profile_id = "bme-7k-outside-scratch";
    preserve_options.preserve_unchanged_source = false;
    const auto preserved = wormedit::write_bms_legacy_witness(*imported.value.song, preserve_options);
    REQUIRE(preserved.value.has_value());
    CHECK(preserved.ok());
    CHECK(preserved.value->find("#RANDOM 2") != std::string::npos);
    CHECK(preserved.value->find("#ELSE") != std::string::npos);
    CHECK(preserved.value->find("#ENDRANDOM") != std::string::npos);
    CHECK(preserved.value->find("#00002:1.25") != std::string::npos);
    CHECK(preserved.value->find("#00008:0003") != std::string::npos);
    CHECK(preserved.value->find("#00009:0002") != std::string::npos);

    auto flatten_options = preserve_options;
    flatten_options.branch_policy = wormedit::bms_branch_policy_t::flatten_active;
    const auto flattened = wormedit::write_bms_legacy_witness(*imported.value.song, flatten_options);
    INFO((flattened.diagnostics.empty() ? std::string{} : flattened.diagnostics.back().message));
    REQUIRE(flattened.value.has_value());
    CHECK(flattened.ok());
    CHECK(has_warning(flattened, wormedit::bms_write_diagnostic_code_t::lossy_transform));
    CHECK(flattened.value->find("#RANDOM") == std::string::npos);
    CHECK(flattened.value->find("#ELSE") == std::string::npos);
    CHECK(flattened.value->find("#BPM 120") != std::string::npos);
    CHECK(flattened.value->find("#BPM01 180") != std::string::npos);
    CHECK(flattened.value->find("#BPM02 240") != std::string::npos);
    CHECK(flattened.value->find("#STOP01 48") != std::string::npos);
    CHECK(flattened.value->find("#STOP02 96") != std::string::npos);
    CHECK(flattened.value->find("#00002:0.75") != std::string::npos);
    CHECK(flattened.value->find("#00002:1.25") == std::string::npos);
    const auto flattened_again = wormedit::write_bms_legacy_witness(*imported.value.song, flatten_options);
    REQUIRE(flattened_again.value.has_value());
    CHECK(*flattened_again.value == *flattened.value);

    const auto reparsed = parse(*flattened.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reparsed.value.song.has_value());
    CHECK(reparsed.ok());
    const auto& roundtrip = reparsed.value.song->charts.front();
    REQUIRE(roundtrip.bpms.size() == projected.bpms.size());
    REQUIRE(roundtrip.pauses.size() == projected.pauses.size());
    CHECK((roundtrip.measures.front().definition.length ==
           projected.measures.front().definition.length));

    const auto source_timing = wormedit::timing_index_t::from(projected);
    const auto roundtrip_timing = wormedit::timing_index_t::from(roundtrip);
    REQUIRE(source_timing.value.has_value());
    REQUIRE(roundtrip_timing.value.has_value());
    REQUIRE(source_timing.value->rows.size() == roundtrip_timing.value->rows.size());
    for (std::size_t row = 0; row < source_timing.value->rows.size(); ++row) {
        CHECK(source_timing.value->rows[row].effective_bpm ==
              roundtrip_timing.value->rows[row].effective_bpm);
        CHECK(source_timing.value->rows[row].before_delays_seconds ==
              roundtrip_timing.value->rows[row].before_delays_seconds);
        CHECK(source_timing.value->rows[row].event_seconds ==
              roundtrip_timing.value->rows[row].event_seconds);
        CHECK(source_timing.value->rows[row].after_stops_seconds ==
              roundtrip_timing.value->rows[row].after_stops_seconds);
    }

    auto non_bms_pause = *imported.value.song;
    non_bms_pause.charts.front().pauses.front().source_unit = wormedit::pause_unit_t::seconds;
    const auto rejected_pause = wormedit::write_bms_legacy_witness(non_bms_pause, flatten_options);
    CHECK_FALSE(rejected_pause.value.has_value());
    CHECK(has_error(rejected_pause, wormedit::bms_write_diagnostic_code_t::unsupported_feature));

    auto nonterminating = *imported.value.song;
    nonterminating.charts.front().measures.push_back(
        {.id = wormedit::measure_id_t{9'999}, .definition = {.length = {1, 3}}});
    const auto rejected_ratio = wormedit::write_bms_legacy_witness(nonterminating, flatten_options);
    CHECK_FALSE(rejected_ratio.value.has_value());
    CHECK(has_error(rejected_ratio, wormedit::bms_write_diagnostic_code_t::unrepresentable_number));
}

TEST_CASE("BMS export bakes SV recipes into supported SCROLL declarations",
          "[unit][format][bms][writer][sv-recipe]") {
    const auto imported = simple_chart();
    REQUIRE(imported.value.song.has_value());
    auto song = *imported.value.song;
    auto& chart = song.charts.front();
    REQUIRE(chart.measures.size() >= 2);
    chart.sv_recipes.push_back({
        .id = wormedit::recipe_id_t{900004},
        .name = "export guard",
        .range = {{chart.measures[0].id, 0}, {chart.measures[1].id, 0}},
        .output = wormedit::sv_recipe_output_t::sv,
        .curve = wormedit::sv_recipe_curve_t::constant,
        .parameters = {.value_from = {2, 1}},
    });
    const auto written = wormedit::write_bms_legacy_witness(song);
    REQUIRE(written.value);
    CHECK(written.value->find("#SCROLL01 2") != std::string::npos);
    const auto classic = wormedit::write_bms_legacy_witness(song, {.profile = wormedit::bms_export_profile_t::lr2_compatible});
    CHECK(has_error(classic, wormedit::bms_write_diagnostic_code_t::lossy_transform));
}
